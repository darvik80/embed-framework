#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include <memory>

namespace embed {

/// Owns WS2812 strips via LedStripService: start enables RPC, stop detachAll.
/// Dependent applets (e.g. garland) hold refs so led cannot stop while used.
class LedApplet final : public applet::Applet {
public:
    const char* name() const override { return "led"; }
    applet::Kind kind() const override { return applet::Kind::Builtin; }
    applet::State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == applet::State::Running ? 2048 : 0; }
    const char* version() const override { return "1.1.0"; }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override;

private:
    applet::State state_ = applet::State::Stopped;
    bool rpcRegistered_ = false;

    void registerRpc();
    void unregisterRpc();
};

class LedFactory final : public applet::Factory {
public:
    const char* name() const override { return "led"; }
    std::unique_ptr<applet::Applet> create() override
    {
        return std::make_unique<LedApplet>();
    }
};

void registerLedApplets(applet::Runtime& rt);

} // namespace embed
