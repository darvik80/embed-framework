#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace cogitor::iot {

/// Cloud client applet over the active transport.
/// Gates compile-time features (COGITOR_IOT_HAS_*) at runtime via config.
/// Always-on (`Role::Core`) — stop/destroy refused; toggle via config-set.
/// Manifest `properties` lists only features built into the image.
class IotApplet final : public embed::applet::Applet {
public:
    const char* name() const override { return "iot"; }
    embed::applet::Kind kind() const override { return embed::applet::Kind::Builtin; }
    embed::applet::Role role() const override { return embed::applet::Role::Core; }
    embed::applet::State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == embed::applet::State::Running ? 3072 : 0; }
    const char* version() const override { return "1.0.0"; }

    /// Needs an active transport; not a hard dependsOn (mqtt XOR coap).
    const char* const* softDepends() const override
    {
        static constexpr const char* kDeps[] = {"mqtt", "coap", nullptr};
        return kDeps;
    }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override;
    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;

private:
    struct Config {
        bool ntpEnabled = true;
        bool logsEnabled = true;
        int logLevel = 2; // INFO
        bool metricsEnabled = true;
        uint32_t metricsPeriodS = 10;
        bool otaEnabled = true;
        bool attrsEnabled = true;
    };

    embed::applet::State state_ = embed::applet::State::Stopped;
    Config cfg_{};

    void loadConfig();
    esp_err_t saveConfig() const;
    void applyConfig() const;
    static const char* levelName(int level);
    static bool parseLevel(std::string_view s, int& out);
};

class IotFactory final : public embed::applet::Factory {
public:
    const char* name() const override { return "iot"; }
    embed::applet::Role role() const override { return embed::applet::Role::Core; }
    std::unique_ptr<embed::applet::Applet> create() override
    {
        return std::make_unique<IotApplet>();
    }
};

void registerIotApplet(embed::applet::Runtime& rt);

} // namespace cogitor::iot
