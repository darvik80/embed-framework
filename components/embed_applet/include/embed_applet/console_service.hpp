#pragma once

#include "embed/embed.hpp"

#include "esp_err.h"
#include "esp_timer.h"

#include <cstddef>

namespace embed::applet {

/// Operator console: one line protocol (`console.hpp`) with two front-ends —
/// UART (driver + polling) and Cogitor RPC (`cmd`, install-*/source-* lines).
///
/// The `uart` and `rpc` capabilities toggle a front-end here; neither owns the
/// parser, the hooks, nor the transfer state.
class ConsoleService : public Service {
public:
    ConsoleService() = default;

    const char* serviceName() const override { return "ConsoleService"; }

    void start() override {}
    void stop() override
    {
        disableUart();
        disableRpc();
    }

    esp_err_t enableUart();
    void disableUart();
    [[nodiscard]] bool uartEnabled() const { return uartEnabled_; }

    void enableRpc();
    void disableRpc();
    [[nodiscard]] bool rpcEnabled() const { return rpcEnabled_; }

    /// Filtered command for RPC `cmd` (no reboot, no streaming).
    int execRpc(const char* line, char* out, size_t cap);
    /// Transfer line for RPC install-*/source-* (PUT/D/END/ABORT only).
    int execTransfer(const char* line, char* out, size_t cap);

    void abortTransfer(bool sendReply = false);

private:
    void refreshHooks();
    static void onPoll(void* arg);
    void pollUart();

    bool uartEnabled_ = false;
    bool rpcEnabled_ = false;
    esp_timer_handle_t pollTimer_ = nullptr;
    bool driverOwned_ = false;
};

} // namespace embed::applet
