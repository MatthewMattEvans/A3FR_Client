#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <iostream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using FnVersion = void (*)(char*, int);
using FnExt     = void (*)(char*, int, const char*);
using FnArgs    = int (*)(char*, int, const char*, const char**, int);
using FnRegCb   = void (*)(int (*)(const char*, const char*, const char*));

struct Reassembled {
    std::string kind;
    int total = 0;
    int received = 0;
    std::vector<std::string> parts;
    bool done = false;
    std::string full;
};

std::mutex g_cbMutex;
std::map<std::string, Reassembled> g_reqs;

int TestCallback(const char* /*name*/, const char* function, const char* data) {
    std::string hdr(function);
    std::vector<std::string> fields;
    std::size_t start = 0;
    while (true) {
        const auto pos = hdr.find('|', start);
        if (pos == std::string::npos) {
            fields.push_back(hdr.substr(start));
            break;
        }
        fields.push_back(hdr.substr(start, pos - start));
        start = pos + 1;
    }
    if (fields.size() < 4) {
        return 0;
    }

    const std::string& reqId = fields[0];
    const std::string& kind  = fields[1];
    const int idx            = std::stoi(fields[2]);
    const int total          = std::stoi(fields[3]);

    std::lock_guard<std::mutex> lock(g_cbMutex);
    auto& r = g_reqs[reqId];
    if (r.parts.empty()) {
        r.kind = kind;
        r.total = total;
        r.parts.resize(static_cast<std::size_t>(total));
    }
    if (idx >= 0 && idx < total) {
        r.parts[static_cast<std::size_t>(idx)] = data;
        ++r.received;
        if (r.received == r.total) {
            for (const auto& p : r.parts) {
                r.full += p;
            }
            r.done = true;
        }
    }
    return 0;
}

bool WaitReq(const std::string& reqId, int timeoutMs, Reassembled& out) {
    const int steps = timeoutMs / 10;
    for (int i = 0; i < steps; ++i) {
        {
            std::lock_guard<std::mutex> lock(g_cbMutex);
            auto it = g_reqs.find(reqId);
            if (it != g_reqs.end() && it->second.done) {
                out = it->second;
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

} // namespace

int main() {
    HMODULE dll = LoadLibraryA("A3FR_Client_x64.dll");
    if (!dll) {
        std::cerr << "[FAIL] Unable to load A3FR_Client_x64.dll (err=" << GetLastError() << ")\n";
        return 1;
    }

    auto fnVersion = reinterpret_cast<FnVersion>(GetProcAddress(dll, "RVExtensionVersion"));
    auto fnExt     = reinterpret_cast<FnExt>(GetProcAddress(dll, "RVExtension"));
    auto fnArgs    = reinterpret_cast<FnArgs>(GetProcAddress(dll, "RVExtensionArgs"));
    auto fnRegCb   = reinterpret_cast<FnRegCb>(GetProcAddress(dll, "RVExtensionRegisterCallback"));

    if (!fnVersion || !fnExt || !fnArgs || !fnRegCb) {
        std::cerr << "[FAIL] Missing required Arma 3 RVExtension* export\n";
        FreeLibrary(dll);
        return 1;
    }

    fnRegCb(&TestCallback);

    char buf[1024] = {};
    fnVersion(buf, sizeof(buf));
    std::cout << "[OK] RVExtensionVersion: " << buf << "\n";

    fnExt(buf, sizeof(buf), "ping");
    std::cout << "[OK] ping: " << buf << "\n";

    // Sandbox URL checks (including CDN subdomain)
    const char* okUrl[] = {"\"https://cdn.fishersreborn.fr/uploads/fphone/test.jpg\""};
    const int rcOk = fnArgs(buf, sizeof(buf), "check_url", okUrl, 1);
    std::cout << "[OK] check_url(cdn): rc=" << rcOk << " body=" << buf << "\n";

    const char* badUrl[] = {"\"https://evil.example.com/uploads/x.jpg\""};
    const int rcBad = fnArgs(buf, sizeof(buf), "check_url", badUrl, 1);
    std::cout << "[OK] check_url(blocked): rc=" << rcBad << " body=" << buf << "\n";

    // Phase 1: Clear cache before test
    fnExt(buf, sizeof(buf), "cache_clear");
    std::cout << "[OK] cache_clear: " << buf << "\n";

    // Blocked fetch_image must emit error|blocked_url
    const char* badFetch[] = {"\"req_bad_img\"", "\"https://evil.example.com/uploads/x.png\""};
    fnArgs(buf, sizeof(buf), "fetch_image", badFetch, 2);
    Reassembled badRes;
    const bool gotBad = WaitReq("req_bad_img", 5000, badRes);
    std::cout << "[OK] fetch_image(blocked): got=" << gotBad
              << " kind=" << badRes.kind << " body=" << badRes.full << "\n";

    // Live HTTPS fetch from fishersreborn.fr (1st = network, 2nd = local disk cache)
    const char* liveFetch1[] = {"\"req_img_1\"", "\"https://fishersreborn.fr/brand/favicon.png\""};
    const auto t0 = std::chrono::steady_clock::now();
    fnArgs(buf, sizeof(buf), "fetch_image", liveFetch1, 2);
    Reassembled img1;
    const bool got1 = WaitReq("req_img_1", 10000, img1);
    const auto ms1 = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();
    std::cout << "[OK] fetch_image(net): got=" << got1 << " kind=" << img1.kind
              << " chunks=" << img1.total << " len=" << img1.full.size()
              << " prefix=" << img1.full.substr(0, 24) << " (" << ms1 << " ms)\n";

    const char* liveFetch2[] = {"\"req_img_2\"", "\"https://fishersreborn.fr/brand/favicon.png\""};
    const auto t1 = std::chrono::steady_clock::now();
    fnArgs(buf, sizeof(buf), "fetch_image", liveFetch2, 2);
    Reassembled img2;
    const bool got2 = WaitReq("req_img_2", 5000, img2);
    const auto ms2 = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t1).count();
    std::cout << "[OK] fetch_image(cache): got=" << got2 << " kind=" << img2.kind
              << " same=" << (img1.full == img2.full) << " (" << ms2 << " ms)\n";

    fnExt(buf, sizeof(buf), "cache_stats");
    std::cout << "[OK] cache_stats: " << buf << "\n";

    fnExt(buf, sizeof(buf), "cache_clear");
    std::cout << "[OK] cache_clear(cleanup): " << buf << "\n";

    // Phase 2: Invalid screenshot filename must be rejected by disk sandbox
    const char* badUpload[] = {"\"req_bad_up\"", "\"../secret.png\"", "\"tok_test\"", "\"Camera\""};
    fnArgs(buf, sizeof(buf), "upload_photo", badUpload, 4);
    Reassembled badUpRes;
    const bool gotBadUp = WaitReq("req_bad_up", 5000, badUpRes);
    std::cout << "[OK] upload_photo(invalid_filename): got=" << gotBadUp
              << " kind=" << badUpRes.kind << " body=" << badUpRes.full << "\n";

    // Phase 3: Radio stream URL validation + volume/status/stop
    const char* badRadio[] = {"\"file:///C:/Windows/win.ini\"", "\"0.5\""};
    const int rcBadRadio = fnArgs(buf, sizeof(buf), "radio_play", badRadio, 2);
    std::cout << "[OK] radio_play(blocked file://): rc=" << rcBadRadio << " body=" << buf << "\n";

    const char* badRadioLocal[] = {"\"https://127.0.0.1/stream.mp3\"", "\"0.5\""};
    const int rcBadRadioLocal = fnArgs(buf, sizeof(buf), "radio_play", badRadioLocal, 2);
    std::cout << "[OK] radio_play(blocked local IP): rc=" << rcBadRadioLocal << " body=" << buf << "\n";

    const char* volArg[] = {"\"0.42\""};
    const int rcVol = fnArgs(buf, sizeof(buf), "radio_volume", volArg, 1);
    fnExt(buf, sizeof(buf), "radio_status");
    std::cout << "[OK] radio_status: rcVol=" << rcVol << " body=" << buf << "\n";

    // Phase 4: CinemaCache stats + security checks (blocked host + unsupported extension)
    fnExt(buf, sizeof(buf), "cinema_stats");
    std::cout << "[OK] cinema_stats: " << buf << "\n";

    const char* badCinExt[] = {"\"req_cin_ext\"", "\"https://fishersreborn.fr/uploads/cinema/bad.exe\""};
    fnArgs(buf, sizeof(buf), "cinema_download", badCinExt, 2);
    Reassembled badCinRes;
    const bool gotBadCin = WaitReq("req_cin_ext", 5000, badCinRes);
    std::cout << "[OK] cinema_download(bad_ext): got=" << gotBadCin
              << " kind=" << badCinRes.kind << " body=" << badCinRes.full << "\n";

    // Phase 5: Hardening & stress tests (cinema_list, rapid radio state ops, concurrent cache hits, cancel)
    const char* cinListArgs[] = {"\"req_cin_list\""};
    fnArgs(buf, sizeof(buf), "cinema_list", cinListArgs, 1);
    Reassembled cinListRes;
    const bool gotCinList = WaitReq("req_cin_list", 10000, cinListRes);
    std::cout << "[OK] cinema_list: got=" << gotCinList
              << " kind=" << cinListRes.kind << " len=" << cinListRes.full.size() << "\n";

    bool stressRadioOk = true;
    for (int i = 0; i < 20; ++i) {
        const std::string v = "\"" + std::to_string((i % 10) * 0.1) + "\"";
        const char* va[] = {v.c_str()};
        const char* ma[] = {(i % 2 == 0) ? "\"1\"" : "\"0\""};
        if (fnArgs(buf, sizeof(buf), "radio_volume", va, 1) != 0) stressRadioOk = false;
        if (fnArgs(buf, sizeof(buf), "radio_mute", ma, 1) != 0) stressRadioOk = false;
    }
    fnExt(buf, sizeof(buf), "radio_stop");
    fnExt(buf, sizeof(buf), "cinema_cancel");
    std::cout << "[OK] stress(radio x20 + cinema_cancel): ok=" << stressRadioOk << "\n";

    // Concurrent burst of 5 image cache hits
    bool burstOk = true;
    for (int i = 0; i < 5; ++i) {
        const std::string rid = "\"req_burst_" + std::to_string(i) + "\"";
        const char* ba[] = {rid.c_str(), "\"https://fishersreborn.fr/brand/favicon.png\""};
        fnArgs(buf, sizeof(buf), "fetch_image", ba, 2);
    }
    for (int i = 0; i < 5; ++i) {
        Reassembled br;
        if (!WaitReq("req_burst_" + std::to_string(i), 10000, br) || br.kind != "image") {
            burstOk = false;
        }
    }
    std::cout << "[OK] stress(fetch_image burst x5): ok=" << burstOk << "\n";
    fnExt(buf, sizeof(buf), "cache_clear");

    fnExt(buf, sizeof(buf), "shutdown");
    std::cout << "[OK] shutdown: " << buf << "\n";

    const bool passed =
        (rcOk == 0 && rcBad != 0 &&
         rcBadRadio != 0 && rcBadRadioLocal != 0 && rcVol == 0 &&
         gotBad && badRes.kind == "error" && badRes.full == "blocked_url" &&
         gotBadUp && badUpRes.kind == "error" && badUpRes.full == "invalid_filename" &&
         gotBadCin && badCinRes.kind == "error" && badCinRes.full == "unsupported_format" &&
         gotCinList && cinListRes.kind == "cinema_list" && !cinListRes.full.empty() &&
         stressRadioOk && burstOk &&
         got1 && img1.kind == "image" && img1.full.rfind("data:image/png;base64,", 0) == 0 &&
         got2 && img2.kind == "image" && img1.full == img2.full);

    FreeLibrary(dll);
    return passed ? 0 : 1;
}
