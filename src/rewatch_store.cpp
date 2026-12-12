#include "a3fr/rewatch_store.hpp"
#include "a3fr/http_client.hpp"
#include "a3fr/sandbox.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace a3fr::rewatch {

namespace {

constexpr std::size_t kMaxClipBytes = 16u * 1024u * 1024u; // 16 MiB cap
constexpr double      kMaxInterpJumpM = 250.0;

struct PlayerState {
    std::string cid;
    std::string name;
    std::string job;
    double      x = 0.0;
    double      y = 0.0;
    double      z = 0.0;
    double      dir = 0.0;
    std::string stance;
    std::string wep;
    std::string vehCls;
    std::string vehRole;
    int         spd = 0;
    int         alive = 1;
    int         cuffed = 0;
};

struct Frame {
    double                   t = 0.0;
    std::vector<PlayerState> players;
};

struct EventEntry {
    double      tSec = 0.0;
    std::string type;
    std::string actorCid;
    std::string actorName;
    std::string targetCid;
    std::string targetName;
    double      x = 0.0;
    double      y = 0.0;
    double      z = 0.0;
    int         dir = 0;
    std::string meta;
};

struct ClipMemory {
    bool                    loaded = false;
    int                     clipId = 0;
    std::string             title;
    double                  minT = 0.0;
    double                  maxT = 0.0;
    std::vector<Frame>      frames;
    std::vector<EventEntry> events;
};

std::mutex g_mutex;
ClipMemory g_clip;

std::vector<std::string> SplitPipe(const std::string& line) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= line.size()) {
        const std::size_t pos = line.find('|', start);
        if (pos == std::string::npos) {
            out.push_back(line.substr(start));
            break;
        }
        out.push_back(line.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

double SafeDouble(const std::string& s, double fallback = 0.0) {
    try {
        return s.empty() ? fallback : std::stod(s);
    } catch (...) {
        return fallback;
    }
}

int SafeInt(const std::string& s, int fallback = 0) {
    try {
        return s.empty() ? fallback : std::stoi(s);
    } catch (...) {
        return fallback;
    }
}

std::string SqfQuote(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        if (c == '"') {
            out.push_back('"');
            out.push_back('"');
        } else if (c == '\r' || c == '\n') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

std::string FmtNum(double v) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

double LerpAngleDeg(double a, double b, double alpha) {
    double diff = std::fmod(b - a + 540.0, 360.0) - 180.0;
    double res = std::fmod(a + diff * alpha + 360.0, 360.0);
    if (res < 0.0) {
        res += 360.0;
    }
    return res;
}

} // namespace

LoadResult LoadClipFromUrl(const std::string& url) {
    LoadResult res;
    const auto validated = sandbox::ValidateHttpsUrl(url);
    if (!validated) {
        res.errorCode = "blocked_url";
        res.errorDetail = "Only fishersreborn.fr /api/client-dll/ HTTPS URLs are permitted.";
        return res;
    }

    const auto httpRes = http::GetHttps(validated->host, validated->path, kMaxClipBytes);
    if (!httpRes.ok) {
        res.errorCode = httpRes.errorCode.empty() ? "http_error" : httpRes.errorCode;
        res.errorDetail = "status=" + std::to_string(httpRes.statusCode);
        return res;
    }

    const std::string body(reinterpret_cast<const char*>(httpRes.body.data()), httpRes.body.size());
    if (body.rfind("ERR|", 0) == 0) {
        res.errorCode = body.substr(4);
        return res;
    }

    ClipMemory parsed;
    std::istringstream iss(body);
    std::string line;
    Frame* currentFrame = nullptr;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        const auto cols = SplitPipe(line);
        if (cols.empty()) {
            continue;
        }
        const std::string& tag = cols[0];
        if (tag == "META" && cols.size() >= 7) {
            parsed.clipId = SafeInt(cols[1], 0);
            parsed.title  = cols[2];
            parsed.minT   = SafeDouble(cols[3], 0.0);
            parsed.maxT   = SafeDouble(cols[4], 0.0);
        } else if (tag == "F" && cols.size() >= 2) {
            Frame f;
            f.t = SafeDouble(cols[1], 0.0);
            parsed.frames.push_back(std::move(f));
            currentFrame = &parsed.frames.back();
        } else if (tag == "P" && currentFrame != nullptr && cols.size() >= 15) {
            PlayerState ps;
            ps.cid     = cols[1];
            ps.name    = cols[2];
            ps.job     = cols[3];
            ps.x       = SafeDouble(cols[4], 0.0);
            ps.y       = SafeDouble(cols[5], 0.0);
            ps.z       = SafeDouble(cols[6], 0.0);
            ps.dir     = SafeDouble(cols[7], 0.0);
            ps.stance  = cols[8];
            ps.wep     = cols[9];
            ps.vehCls  = cols[10];
            ps.vehRole = cols[11];
            ps.spd     = SafeInt(cols[12], 0);
            ps.alive   = SafeInt(cols[13], 1);
            ps.cuffed  = SafeInt(cols[14], 0);
            currentFrame->players.push_back(std::move(ps));
        } else if (tag == "E" && cols.size() >= 12) {
            EventEntry ev;
            ev.tSec       = SafeDouble(cols[1], 0.0);
            ev.type       = cols[2];
            ev.actorCid   = cols[3];
            ev.actorName  = cols[4];
            ev.targetCid  = cols[5];
            ev.targetName = cols[6];
            ev.x          = SafeDouble(cols[7], 0.0);
            ev.y          = SafeDouble(cols[8], 0.0);
            ev.z          = SafeDouble(cols[9], 0.0);
            ev.dir        = SafeInt(cols[10], 0);
            ev.meta       = cols[11];
            parsed.events.push_back(std::move(ev));
        }
    }

    if (parsed.frames.empty()) {
        res.errorCode = "empty_clip";
        res.errorDetail = "No frames found in clip payload.";
        return res;
    }

    std::sort(parsed.frames.begin(), parsed.frames.end(),
              [](const Frame& a, const Frame& b) { return a.t < b.t; });
    std::sort(parsed.events.begin(), parsed.events.end(),
              [](const EventEntry& a, const EventEntry& b) { return a.tSec < b.tSec; });

    parsed.minT = parsed.frames.front().t;
    parsed.maxT = parsed.frames.back().t;
    parsed.loaded = true;

    const std::string summary =
        std::to_string(parsed.clipId) + "|" +
        parsed.title + "|" +
        FmtNum(parsed.minT) + "|" +
        FmtNum(parsed.maxT) + "|" +
        std::to_string(parsed.frames.size()) + "|" +
        std::to_string(parsed.events.size());

    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_clip = std::move(parsed);
    }

    res.ok = true;
    res.payload = summary;
    return res;
}

std::string GetInterpolatedFrameSqf(double tSec) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_clip.loaded || g_clip.frames.empty()) {
        return "[]";
    }

    const auto& frames = g_clip.frames;
    const double clampedT = std::clamp(tSec, g_clip.minT, g_clip.maxT);

    // Binary search for highest index with frames[idx].t <= clampedT
    std::size_t lo = 0;
    std::size_t hi = frames.size() - 1;
    while (lo < hi) {
        const std::size_t mid = (lo + hi + 1) / 2;
        if (frames[mid].t <= clampedT) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }

    const Frame& frA = frames[lo];
    const Frame& frB = frames[(lo + 1 < frames.size()) ? (lo + 1) : lo];
    const double dt = frB.t - frA.t;
    const double alpha = (dt > 1e-4) ? std::clamp((clampedT - frA.t) / dt, 0.0, 1.0) : 0.0;

    std::unordered_map<std::string, const PlayerState*> mapB;
    mapB.reserve(frB.players.size());
    for (const auto& pb : frB.players) {
        mapB[pb.cid] = &pb;
    }

    std::string out = "[";
    bool first = true;
    for (const auto& pa : frA.players) {
        if (pa.x < 20.0 && pa.y < 20.0) {
            continue;
        }
        double ix = pa.x;
        double iy = pa.y;
        double iz = pa.z;
        double idir = pa.dir;
        const PlayerState* activeState = &pa;

        if (alpha > 0.0) {
            const auto it = mapB.find(pa.cid);
            if (it != mapB.end()) {
                const PlayerState* pb = it->second;
                if (pa.vehCls != pb->vehCls) {
                    // Never interpolate a vehicle toward a dismounted player (or vice versa): snap cleanly.
                    if (alpha >= 0.35) {
                        activeState = pb;
                        ix = pb->x;
                        iy = pb->y;
                        iz = pb->z;
                        idir = pb->dir;
                    }
                } else {
                    const double dx = pb->x - ix;
                    const double dy = pb->y - iy;
                    if (std::hypot(dx, dy) <= kMaxInterpJumpM) {
                        ix += dx * alpha;
                        iy += dy * alpha;
                        iz += (pb->z - iz) * alpha;
                        idir = LerpAngleDeg(idir, pb->dir, alpha);
                    }
                }
            }
        }

        if (!first) {
            out.push_back(',');
        }
        first = false;
        out.push_back('[');
        out += SqfQuote(activeState->cid) + "," +
               SqfQuote(activeState->name) + "," +
               SqfQuote(activeState->job) + "," +
               FmtNum(ix) + "," +
               FmtNum(iy) + "," +
               FmtNum(iz) + "," +
               std::to_string(static_cast<int>(std::lround(idir))) + "," +
               SqfQuote(activeState->stance) + "," +
               SqfQuote(activeState->wep) + "," +
               SqfQuote(activeState->vehCls) + "," +
               SqfQuote(activeState->vehRole) + "," +
               std::to_string(activeState->spd) + "," +
               std::to_string(activeState->alive) + "," +
               std::to_string(activeState->cuffed);
        out.push_back(']');
    }
    out.push_back(']');
    return out;
}

std::string GetEventsWindowSqf(double tSec, double windowSec) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_clip.loaded || g_clip.events.empty()) {
        return "[]";
    }

    const double w = std::clamp(windowSec, 0.2, 30.0);
    const double tLo = tSec - w;
    const double tHi = tSec + 0.25;

    std::string out = "[";
    bool first = true;
    int count = 0;
    for (const auto& ev : g_clip.events) {
        if (ev.tSec < tLo) {
            continue;
        }
        if (ev.tSec > tHi || count >= 40) {
            break;
        }
        if (ev.type == "appearance") {
            continue;
        }
        if (!first) {
            out.push_back(',');
        }
        first = false;
        ++count;
        out.push_back('[');
        out += FmtNum(ev.tSec) + "," +
               SqfQuote(ev.type) + "," +
               SqfQuote(ev.actorName) + "," +
               SqfQuote(ev.targetName) + "," +
               FmtNum(ev.x) + "," +
               FmtNum(ev.y) + "," +
               FmtNum(ev.z) + "," +
               std::to_string(ev.dir) + "," +
               SqfQuote(ev.meta);
        out.push_back(']');
    }
    out.push_back(']');
    return out;
}

std::string GetAppearancesSqf() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_clip.loaded || g_clip.events.empty()) {
        return "[]";
    }
    std::string out = "[";
    bool first = true;
    int count = 0;
    for (const auto& ev : g_clip.events) {
        if (ev.type != "appearance" && ev.type != "veh_in") {
            continue;
        }
        if (count >= 120) {
            break;
        }
        if (!first) {
            out.push_back(',');
        }
        first = false;
        ++count;
        out.push_back('[');
        out += FmtNum(ev.tSec) + "," +
               SqfQuote(ev.type) + "," +
               SqfQuote(ev.actorCid) + "," +
               SqfQuote(ev.meta);
        out.push_back(']');
    }
    out.push_back(']');
    return out;
}

StatusInfo GetStatus() {
    std::lock_guard<std::mutex> lock(g_mutex);
    StatusInfo st;
    st.loaded     = g_clip.loaded;
    st.clipId     = g_clip.clipId;
    st.minT       = g_clip.minT;
    st.maxT       = g_clip.maxT;
    st.frameCount = g_clip.frames.size();
    st.eventCount = g_clip.events.size();
    return st;
}

void Unload() {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_clip = ClipMemory{};
}

} // namespace a3fr::rewatch
