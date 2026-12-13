#pragma once

#include <string>

namespace embed::applet {

/// Result of a lifecycle RPC mapped to Cogitor codes.
struct OpResult {
    int code = 0;
    const char* message = "ok";
    std::string dataJson;
};

} // namespace embed::applet
