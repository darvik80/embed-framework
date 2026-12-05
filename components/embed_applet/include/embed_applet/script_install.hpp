#pragma once

#include "embed_applet/runtime.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace embed::script {

struct InstallRequest {
    std::string name;
    std::string url;
    std::string sha256Hex;
    size_t size = 0;
    std::string signatureB64;
    std::string kid;
    std::string manifestUrl;
    std::string manifestSha256Hex;
    std::string manifestSignatureB64;
    /// "lua" | "wasm" (empty → detect from URL / manifest).
    std::string lang;
};

struct InstallJob {
    std::string id;
    std::string name;
    std::string stage{"download"}; // download|verify|write|done|failed
    int progress = 0;
    std::string error;
    bool abort = false;
};

/// Start async install. Requires EMBED_APPLET_LUA and/or EMBED_APPLET_WASM.
applet::OpResult startInstall(const InstallRequest& req);

applet::OpResult installStatus(std::string_view jobId);
applet::OpResult installAbort(std::string_view jobId);
applet::OpResult removeScript(std::string_view name);

} // namespace embed::script
