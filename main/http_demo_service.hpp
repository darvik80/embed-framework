#pragma once

#include "embed/embed.hpp"
#include "embed_applet/capability.hpp"
#include "embed_core/wifi_service.hpp"
#include "embed_http_server/http_server.hpp"

namespace embed {
namespace applet {
class Runtime;
}

/// Demo HTTP/1.1 surface analogous to stm32-appcore `http` applet routes:
///   GET /              — clay-cat HTML landing (STM32-style)
///   GET /cat.jpg       — embedded cat asset
///   GET /api/status    — JSON gateway snapshot
///   GET /api/led/{on,off,toggle} — JSON + logical LED
///   GET /led/{on,off,toggle}     — HTML ack
///   GET /ip            — plain-text STA IP
///
/// Lives in `main` (app demo), not in embed_http_server.
/// Routes registered with C++20 capturing lambdas via `HttpServer::get`.
/// Starts on WifiConnected (port from Kconfig); stops on disconnect / disable.
class HttpDemoService : public Service, public applet::Capability {
public:
    const char* serviceName() const override { return "HttpDemoService"; }

    void start() override;
    void stop() override;

    [[nodiscard]] applet::State state() const override;
    [[nodiscard]] size_t ramBytes() const override;
    esp_err_t enable() override;
    void disable() override;
    [[nodiscard]] const char* failReason() const override { return fail_; }

private:
    HttpServer http_;
    bool want_ = false;
    bool running_ = false;
    bool led_ = false;
    char ip_[20]{};
    char fail_[48]{};

    Slot<WifiConnected> wifiUp_{onWifiUp, this};
    Slot<WifiDisconnected> wifiDown_{onWifiDown, this};

    static void onWifiUp(const WifiConnected& msg, void* ctx);
    static void onWifiDown(const WifiDisconnected& msg, void* ctx);

    esp_err_t startServer();
    void stopServer();
    void applyLed(bool on);
    void fillStatusJson(char* out, size_t cap) const;
    [[nodiscard]] bool applyLedFromUri(const char* uri);
};

void registerHttpDemoApplet(applet::Runtime& rt);

} // namespace embed
