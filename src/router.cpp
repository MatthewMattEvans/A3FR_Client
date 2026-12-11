#include "a3fr/router.hpp"
#include "a3fr/callback.hpp"
#include "a3fr/cinema_cache.hpp"
#include "a3fr/media_cache.hpp"
#include "a3fr/photo_upload.hpp"
#include "a3fr/radio_player.hpp"
#include "a3fr/rewatch_store.hpp"
#include "a3fr/sandbox.hpp"
#include "a3fr/version.hpp"
#include "a3fr/worker.hpp"

#include <string>

namespace a3fr {

std::string UnquoteArmaArg(const char* raw) {
    if (!raw) {
        return {};
    }
    std::string s(raw);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        s = s.substr(1, s.size() - 2);
        std::string unescaped;
        unescaped.reserve(s.size());
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '"' && i + 1 < s.size() && s[i + 1] == '"') {
                unescaped.push_back('"');
                ++i;
            } else {
                unescaped.push_back(s[i]);
            }
        }
        return unescaped;
    }
    return s;
}

CommandResult DispatchCommand(const std::string& cmd, const std::vector<std::string>& args) {
    if (cmd == "version") {
        return {0, kExtensionVersion};
    }

    if (cmd == "ping") {
        return {0, "pong"};
    }

    if (cmd == "status") {
        const bool cbReady = CallbackDispatcher::Instance().IsRegistered();
        const bool workerUp = WorkerQueue::Instance().IsRunning();
        const std::string body =
            std::string("OK|v=") + kExtensionVersion +
            "|proto=" + std::to_string(kProtocolVersion) +
            "|cb=" + (cbReady ? "1" : "0") +
            "|worker=" + (workerUp ? "1" : "0");
        return {0, body};
    }

    // Async echo test validating worker thread + chunked ExtensionCallback pipeline.
    if (cmd == "ping_async") {
        const std::string reqId = args.empty() ? "ping_0" : args[0];
        const std::string payload = args.size() >= 2 ? args[1] : "pong_async";
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, payload]() {
            CallbackDispatcher::Instance().Emit(reqId, "pong", payload);
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    // Diagnostic check for URL sandbox validation (used in smoke tests / dev).
    if (cmd == "check_url") {
        if (args.empty()) {
            return {1, "ERR|missing_url"};
        }
        const auto validated = sandbox::ValidateHttpsUrl(args[0]);
        return validated ? CommandResult{0, "OK|allowed"} : CommandResult{1, "ERR|blocked"};
    }

    // Phase 1: Async HTTPS image fetch with local LRU disk cache.
    if (cmd == "fetch_image") {
        if (args.size() < 2 || args[0].empty() || args[1].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId = args[0];
        const std::string url = args[1];
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, url]() {
            const auto res = media::FetchImageDataUri(url);
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "image", res.dataUri);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, res.errorDetail);
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    if (cmd == "cache_stats") {
        const auto stats = media::GetCacheStats();
        return {0, "OK|files=" + std::to_string(stats.fileCount) +
                   "|bytes=" + std::to_string(stats.totalBytes)};
    }

    if (cmd == "cache_clear") {
        const std::size_t removed = media::ClearCache();
        return {0, "OK|removed=" + std::to_string(removed)};
    }

    // Phase 2: Async screenshot JPEG compression (WIC) + tokenized HTTPS upload.
    if (cmd == "upload_photo") {
        if (args.size() < 3 || args[0].empty() || args[1].empty() || args[2].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId    = args[0];
        const std::string filename = args[1];
        const std::string token    = args[2];
        const std::string album    = args.size() >= 4 ? args[3] : "Camera";
        const std::string cropSpec = args.size() >= 5 ? args[4] : "";
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, filename, token, album, cropSpec]() {
            const auto res = photo::UploadPhoneScreenshot(filename, token, album, cropSpec);
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "photo_uploaded", res.payload);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, res.errorDetail);
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    // Phase 3: HTTPS Webradio streaming (Windows Media Foundation audio-only).
    if (cmd == "radio_play") {
        if (args.empty() || args[0].empty()) {
            return {1, "ERR|missing_url"};
        }
        const std::string url = args[0];
        if (!radio::ValidateStreamUrl(url)) {
            return {1, "ERR|blocked_stream_url"};
        }
        float vol = 0.65f;
        if (args.size() >= 2 && !args[1].empty()) {
            try { vol = std::stof(args[1]); } catch (...) {}
        }
        const bool queued = WorkerQueue::Instance().Enqueue([url, vol]() {
            radio::RadioPlayer::Instance().Play(url, vol);
        });
        return queued ? CommandResult{0, "OK|playing"} : CommandResult{2, "ERR|queue_full"};
    }

    if (cmd == "radio_stop") {
        const bool queued = WorkerQueue::Instance().Enqueue([]() {
            radio::RadioPlayer::Instance().Stop();
        });
        return queued ? CommandResult{0, "OK|stopped"} : CommandResult{2, "ERR|queue_full"};
    }

    if (cmd == "radio_volume") {
        if (args.empty()) {
            return {1, "ERR|missing_volume"};
        }
        float vol = 0.65f;
        try { vol = std::stof(args[0]); } catch (...) { return {1, "ERR|bad_volume"}; }
        radio::RadioPlayer::Instance().SetVolume(vol);
        return {0, "OK"};
    }

    if (cmd == "radio_mute") {
        const bool muted = (!args.empty() && (args[0] == "1" || args[0] == "true"));
        radio::RadioPlayer::Instance().SetMuted(muted);
        return {0, muted ? "OK|muted=1" : "OK|muted=0"};
    }

    if (cmd == "radio_status") {
        const auto st = radio::RadioPlayer::Instance().GetStatus();
        return {0, std::string("OK|playing=") + (st.playing ? "1" : "0") +
                   "|muted=" + (st.muted ? "1" : "0") +
                   "|vol=" + std::to_string(static_cast<int>(st.volume * 100.0f + 0.5f))};
    }

    // Phase 4: Async server-side YouTube/.ogv preparation on fishersreborn.fr.
    if (cmd == "cinema_prepare") {
        if (args.size() < 2 || args[0].empty() || args[1].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId = args[0];
        const std::string url   = args[1];
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, url]() {
            const auto res = cinema::PrepareVideo(url, [&reqId](std::string_view status) {
                CallbackDispatcher::Instance().Emit(reqId, "progress", status);
            });
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "cinema_prepared", res.payload);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, "");
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    // Phase 4: Async HTTPS Cinema .ogv/.ogg download with progress callbacks & LRU cache.
    if (cmd == "cinema_download") {
        if (args.size() < 2 || args[0].empty() || args[1].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId = args[0];
        const std::string url   = args[1];
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, url]() {
            const auto res = cinema::DownloadMediaFile(
                url,
                [&reqId](int pct, std::uint64_t dl, std::uint64_t total) {
                    const std::string p =
                        std::to_string(pct) + "|" + std::to_string(dl) + "|" + std::to_string(total);
                    CallbackDispatcher::Instance().Emit(reqId, "progress", p);
                });
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "cinema_ready", res.localPath);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, "");
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    if (cmd == "cinema_cancel") {
        cinema::CancelActiveDownload();
        return {0, "OK|cancelled"};
    }

    if (cmd == "cinema_stats") {
        const auto st = cinema::GetCacheStats();
        return {0, "OK|files=" + std::to_string(st.fileCount) +
                   "|bytes=" + std::to_string(st.totalBytes)};
    }

    if (cmd == "cinema_clear") {
        const std::size_t removed = cinema::ClearCache();
        return {0, "OK|removed=" + std::to_string(removed)};
    }

    if (cmd == "cinema_list") {
        if (args.size() < 1 || args[0].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId = args[0];
        const bool queued = WorkerQueue::Instance().Enqueue([reqId]() {
            const auto res = cinema::FetchLibraryJson();
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "cinema_list", res.payload);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, "");
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    // Phase 6: A3FR Rewatch - Async clip download & C++ 60 FPS frame interpolation.
    if (cmd == "rewatch_load") {
        if (args.size() < 2 || args[0].empty() || args[1].empty()) {
            return {1, "ERR|missing_args"};
        }
        const std::string reqId = args[0];
        const std::string url   = args[1];
        const bool queued = WorkerQueue::Instance().Enqueue([reqId, url]() {
            const auto res = rewatch::LoadClipFromUrl(url);
            if (res.ok) {
                CallbackDispatcher::Instance().Emit(reqId, "rewatch_loaded", res.payload);
            } else {
                CallbackDispatcher::Instance().EmitError(reqId, res.errorCode, res.errorDetail);
            }
        });
        if (!queued) {
            return {2, "ERR|queue_full"};
        }
        return {0, "QUEUED|" + reqId};
    }

    if (cmd == "rewatch_frame") {
        if (args.empty() || args[0].empty()) {
            return {1, "ERR|missing_time"};
        }
        double tSec = 0.0;
        try { tSec = std::stod(args[0]); } catch (...) { return {1, "ERR|invalid_time"}; }
        return {0, rewatch::GetInterpolatedFrameSqf(tSec)};
    }

    if (cmd == "rewatch_events") {
        if (args.empty() || args[0].empty()) {
            return {1, "ERR|missing_time"};
        }
        double tSec = 0.0;
        double win  = 2.5;
        try { tSec = std::stod(args[0]); } catch (...) { return {1, "ERR|invalid_time"}; }
        if (args.size() >= 2 && !args[1].empty()) {
            try { win = std::stod(args[1]); } catch (...) {}
        }
        return {0, rewatch::GetEventsWindowSqf(tSec, win)};
    }

    if (cmd == "rewatch_appearances") {
        return {0, rewatch::GetAppearancesSqf()};
    }

    if (cmd == "rewatch_status") {
        const auto st = rewatch::GetStatus();
        return {0, "OK|loaded=" + std::to_string(st.loaded ? 1 : 0) +
                   "|clip=" + std::to_string(st.clipId) +
                   "|frames=" + std::to_string(st.frameCount) +
                   "|events=" + std::to_string(st.eventCount)};
    }

    if (cmd == "rewatch_unload") {
        rewatch::Unload();
        return {0, "OK|unloaded"};
    }

    if (cmd == "shutdown") {
        rewatch::Unload();
        cinema::CancelActiveDownload();
        radio::RadioPlayer::Instance().Shutdown();
        WorkerQueue::Instance().Shutdown();
        return {0, "OK|stopped"};
    }

    return {1, "ERR|unknown_command"};
}

} // namespace a3fr
