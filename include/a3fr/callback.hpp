#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace a3fr {

using ArmaCallbackFn = int (*)(char const* name, char const* function, char const* data);

// Thread-safe dispatcher for Arma 3 ExtensionCallback with automatic chunking.
class CallbackDispatcher {
public:
    static CallbackDispatcher& Instance();

    void Register(ArmaCallbackFn fn);
    bool IsRegistered() const;

    // Sends a single event or splits payload into kMaxChunkBytes chunks.
    // Arma callback function header format: "<reqId>|<kind>|<chunkIdx>|<totalChunks>"
    bool Emit(std::string_view reqId, std::string_view kind, std::string_view payload);

    bool EmitError(std::string_view reqId, std::string_view code, std::string_view detail);

private:
    CallbackDispatcher() = default;
    bool EmitRaw(const std::string& header, const std::string& data);
};

} // namespace a3fr
