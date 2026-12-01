#pragma once

#include <string>
#include <vector>

namespace a3fr {

struct CommandResult {
    int         code = 0;
    std::string body;
};

// Strips outer quotes and unescapes doubled quotes produced by Arma 3 RVExtensionArgs.
std::string UnquoteArmaArg(const char* raw);

// Dispatches synchronous and asynchronous commands from RVExtension / RVExtensionArgs.
CommandResult DispatchCommand(const std::string& cmd, const std::vector<std::string>& args);

} // namespace a3fr
