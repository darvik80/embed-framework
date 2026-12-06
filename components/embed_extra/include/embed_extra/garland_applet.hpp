#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"
#include "esp_timer.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace embed {

/// On-device LED garland (platform plugin `led-garland` config).
/// Depends on `led` applet; drives LedStripService directly (no cloud tick RPC).
class GarlandApplet final : public applet::Applet {
public:
    const char* name() const override { return "garland"; }
    applet::Kind kind() const override { return applet::Kind::Builtin; }
    applet::State state() const override { return state_; }
    size_t ramBytes() const override { return state_ == applet::State::Running ? 4096 : 0; }
    const char* version() const override { return "1.0.0"; }
    const char* dependsOn() const override { return "led"; }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override;
    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;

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

    [[nodiscard]] const char* failReason() const override { return fail_; }
};

class GarlandFactory final : public applet::Factory {
public:
    const char* name() const override { return "garland"; }
    std::unique_ptr<applet::Applet> create() override
    {
        return std::make_unique<GarlandApplet>();
    }
};

} // namespace embed
