#include "a3fr/callback.hpp"
#include "a3fr/router.hpp"
#include "a3fr/version.hpp"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {

void WriteOutput(char* output, int outputSize, const std::string& text) {
    if (!output || outputSize <= 0) {
        return;
    }
    const std::size_t maxCopy = static_cast<std::size_t>(outputSize - 1);
    const std::size_t len = (std::min)(text.size(), maxCopy);
    if (len > 0) {
        std::memcpy(output, text.data(), len);
    }
    output[len] = '\0';
}

} // namespace

extern "C" {

__declspec(dllexport) void RVExtensionVersion(char* output, int outputSize) {
    WriteOutput(output, outputSize, a3fr::kExtensionVersion);
}

__declspec(dllexport) void RVExtensionRegisterCallback(
    int (*callbackProc)(char const* name, char const* function, char const* data)) {
    a3fr::CallbackDispatcher::Instance().Register(callbackProc);
}

__declspec(dllexport) void RVExtension(char* output, int outputSize, const char* function) {
    if (!function) {
        WriteOutput(output, outputSize, "ERR|invalid_command");
        return;
    }
    const auto res = a3fr::DispatchCommand(function, {});
    WriteOutput(output, outputSize, res.body);
}

__declspec(dllexport) int RVExtensionArgs(
    char* output, int outputSize, const char* function, const char** argv, int argc) {
    if (!function) {
        WriteOutput(output, outputSize, "ERR|invalid_command");
        return 1;
    }

    std::vector<std::string> args;
    if (argv && argc > 0) {
        args.reserve(static_cast<std::size_t>(argc));
        for (int i = 0; i < argc; ++i) {
            args.push_back(a3fr::UnquoteArmaArg(argv[i]));
        }
    }

    const auto res = a3fr::DispatchCommand(function, args);
    WriteOutput(output, outputSize, res.body);
    return res.code;
}

} // extern "C"
