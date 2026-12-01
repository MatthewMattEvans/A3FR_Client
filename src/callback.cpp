#include "a3fr/callback.hpp"
#include "a3fr/version.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace a3fr {

namespace {

std::atomic<ArmaCallbackFn> g_callback{nullptr};
std::mutex g_emitMutex;

} // namespace

CallbackDispatcher& CallbackDispatcher::Instance() {
    static CallbackDispatcher instance;
    return instance;
}

void CallbackDispatcher::Register(ArmaCallbackFn fn) {
    g_callback.store(fn, std::memory_order_release);
}

bool CallbackDispatcher::IsRegistered() const {
    return g_callback.load(std::memory_order_acquire) != nullptr;
}

bool CallbackDispatcher::EmitRaw(const std::string& header, const std::string& data) {
    ArmaCallbackFn fn = g_callback.load(std::memory_order_acquire);
    if (!fn) {
        return false;
    }

    // Arma 3 returns -1 when its internal callback queue is full; retry briefly.
    std::lock_guard<std::mutex> lock(g_emitMutex);
    for (int attempt = 0; attempt < 50; ++attempt) {
        const int rc = fn(kExtensionName, header.c_str(), data.c_str());
        if (rc >= 0) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool CallbackDispatcher::Emit(std::string_view reqId, std::string_view kind, std::string_view payload) {
    if (!IsRegistered()) {
        return false;
    }

    const std::size_t totalChunks = payload.empty()
        ? 1
        : (payload.size() + kMaxChunkBytes - 1) / kMaxChunkBytes;

    for (std::size_t idx = 0; idx < totalChunks; ++idx) {
        const std::size_t offset = idx * kMaxChunkBytes;
        const std::size_t len = (payload.size() > offset)
            ? (std::min)(kMaxChunkBytes, payload.size() - offset)
            : 0;

        std::string header;
        header.reserve(reqId.size() + kind.size() + 24);
        header.append(reqId);
        header.push_back('|');
        header.append(kind);
        header.push_back('|');
        header.append(std::to_string(idx));
        header.push_back('|');
        header.append(std::to_string(totalChunks));

        std::string chunk(payload.substr(offset, len));
        if (!EmitRaw(header, chunk)) {
            return false;
        }
    }
    return true;
}

bool CallbackDispatcher::EmitError(std::string_view reqId, std::string_view code, std::string_view detail) {
    std::string body;
    body.reserve(code.size() + detail.size() + 1);
    body.append(code);
    if (!detail.empty()) {
        body.push_back('|');
        body.append(detail);
    }
    return Emit(reqId, "error", body);
}

} // namespace a3fr
