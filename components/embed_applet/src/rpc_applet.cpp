#include "embed_applet/rpc_applet.hpp"
#include "embed_applet/console.hpp"

#include "esp_log.h"

#include <cstdio>
#include <cstring>

namespace embed::applet {

static constexpr char TAG[] = "RpcApplet";

esp_err_t RpcApplet::start()
{
    if (state_ == State::Running) {
        return ESP_OK;
    }

    Console::Hooks h = Console::instance().hooks();
    if (!h.boot) {
        h.boot = [](const char* arg, char* out, size_t cap, void*) -> bool {
            if (!arg || arg[0] == '\0' || std::strcmp(arg, "normal") == 0) {
                std::snprintf(out, cap, "mode=normal");
                return true;
            }
            if (std::strcmp(arg, "safe") == 0) {
                std::snprintf(out, cap, "mode=safe (noop)");
                return true;
            }
            std::snprintf(out, cap, "usage: !BOOT [normal|safe]");
            return false;
        };
        Console::instance().setHooks(h);
    }

    state_ = State::Running;
    ESP_LOGI(TAG, "rpc console ready (cmd via Cogitor when registered)");
    return ESP_OK;
}

esp_err_t RpcApplet::stop()
{
    if (Console::instance().transferActive()) {
        Console::instance().abortTransfer(false);
    }
    state_ = State::Stopped;
    return ESP_OK;
}

int RpcApplet::exec(const char* line, char* out, uint32_t cap)
{
    if (!line || !out || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    if (!consoleCommandAllowed(line)) {
        std::snprintf(out, cap, "!ERR command not allowed over RPC\n");
        return 0;
    }
    return Console::instance().execLine(line, out, cap);
}

int RpcApplet::transfer(const char* line, char* out, uint32_t cap)
{
    if (!line || !out || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    if (!consoleTransferAllowed(line)) {
        std::snprintf(out, cap, "!ERR transfer line not allowed\n");
        return 0;
    }
    return Console::instance().execLine(line, out, cap);
}

} // namespace embed::applet
