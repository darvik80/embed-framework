#pragma once

#include "embed/embed.hpp"
#include "embed_applet/capability.hpp"

#include "esp_err.h"
#include "esp_timer.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace embed {

/// On-device LED garland engine (platform plugin `led-garland` config).
///
/// Registered in ServiceRegistry; drives LedStripService directly. The engine
/// runs only while the `garland` capability is enabled (enable/disable).
class GarlandService : public Service, public applet::Capability {
public:
    GarlandService() = default;

    const char* serviceName() const override { return "GarlandService"; }

    void start() override {}          // engine is capability-gated
    void stop() override { disable(); }

    applet::State state() const override { return state_; }
    size_t ramBytes() const override;
    const char* failReason() const override { return fail_; }

    esp_err_t enable() override;
    void disable() override;

    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;
    static const char* manifestJson();

private:
    static constexpr uint8_t kMaxStrips = 4;

    struct Strip {
        int gpio = 16;
        int length = 8;
    };
    struct Window {
        bool enabled = false;
        char from[6] = "23:00";
        char to[6] = "07:00";
        char effect[16] = "off";
    };
    struct Config {
        Strip strips[kMaxStrips]{};
        uint8_t stripCount = 2;
        char mode[8] = "effect"; // effect | auto
        char effect[16] = "off";
        int intervalMs = 200;
        int autoMs = 8000;
        int brightness = 32;
        char tz[40] = "";
        Window quiet{};
        Window active{};
    };

    applet::State state_ = applet::State::Stopped;
    Config cfg_{};
    int frame_ = 0;
    esp_timer_handle_t timer_ = nullptr;
    char fail_[48]{};

    void loadDefaults();
    void loadConfig();
    esp_err_t saveConfig() const;
    void applyTz() const;
    void attachStrips();
    void paint(bool skipDupStatic);
    void reschedule();
    static void onTick(void* arg);
};

} // namespace embed
