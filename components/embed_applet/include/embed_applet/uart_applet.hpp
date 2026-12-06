#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include "esp_timer.h"

#include <memory>

namespace embed::applet {

/// Operator console over UART — same line protocol as the rpc applet.
class UartApplet final : public Applet {
public:
    UartApplet();
    ~UartApplet() override;

    const char* name() const override { return "uart"; }
    Kind kind() const override { return Kind::Builtin; }
    State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == State::Running ? 4096 : 0; }
    const char* version() const override { return "1.0.0"; }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override
    {
        return "{\"kind\":\"builtin\",\"title\":\"UART console\",\"abi\":1,\"exports\":[]}";
    }

private:
    static void onPoll(void* arg);
    void poll();

    State state_ = State::Stopped;
    esp_timer_handle_t pollTimer_ = nullptr;
    bool driverOwned_ = false;
};

class UartFactory final : public Factory {
public:
    const char* name() const override { return "uart"; }
    std::unique_ptr<Applet> create() override { return std::make_unique<UartApplet>(); }
};

} // namespace embed::applet
