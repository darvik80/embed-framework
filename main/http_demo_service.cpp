#include "http_demo_service.hpp"

#include "embed/registry.hpp"
#include "embed_applet/runtime.hpp"
#include "sdkconfig.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include <cstdio>
#include <cstring>

#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
#include "embed_core/wifi_bridge_service.hpp"
#endif

namespace embed {

namespace {

constexpr char TAG[] = "http.demo";

#include "http_demo_assets/index_html.inc"
#include "http_demo_assets/cat_jpg.inc"

void jsonEscapeSsid(char* dst, size_t cap, const char* ssid)
{
    if (!dst || cap == 0) return;
    size_t o = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(ssid ? ssid : "");
         *p && o + 2 < cap; ++p) {
        if (*p == '"' || *p == '\\') {
            dst[o++] = '\\';
            if (o + 1 >= cap) break;
            dst[o++] = static_cast<char>(*p);
        } else if (*p >= 0x20) {
            dst[o++] = static_cast<char>(*p);
        }
    }
    dst[o] = '\0';
}

esp_err_t reply404(httpd_req_t* req)
{
    char text[96] = "404 Not Found: GET ";
    constexpr size_t prefix = 19;
    const size_t room = sizeof text - prefix - 2;
    size_t i = 0;
    for (; i < room && req->uri[i]; ++i) {
        text[prefix + i] = req->uri[i];
    }
    text[prefix + i++] = '\n';
    text[prefix + i] = '\0';
    httpd_resp_set_status(req, "404 Not Found");
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    return httpd_resp_send(req, text, HTTPD_RESP_USE_STRLEN);
}

} // namespace

void HttpDemoService::start()
{
    auto* wifi = ServiceRegistry::instance().getService<WifiService>();
    if (wifi) {
        wifiUp_.connect(wifi->onConnected);
        wifiDown_.connect(wifi->onDisconnected);
    }
}

void HttpDemoService::stop()
{
    want_ = false;
    stopServer();
    wifiUp_.disconnect();
    wifiDown_.disconnect();
}

applet::State HttpDemoService::state() const
{
    return want_ ? applet::State::Running : applet::State::Stopped;
}

size_t HttpDemoService::ramBytes() const
{
    return running_ ? 12288u : 0u;
}

esp_err_t HttpDemoService::enable()
{
    want_ = true;
    fail_[0] = '\0';
    if (ip_[0] != '\0') {
        return startServer();
    }
    ESP_LOGI(TAG, "enabled; wait Wi-Fi IP");
    return ESP_OK;
}

void HttpDemoService::disable()
{
    want_ = false;
    stopServer();
    ESP_LOGI(TAG, "disabled");
}

void HttpDemoService::onWifiUp(const WifiConnected& msg, void* ctx)
{
    auto* self = static_cast<HttpDemoService*>(ctx);
    std::snprintf(self->ip_, sizeof self->ip_, "%s", msg.ip.c_str());
    if (self->want_) {
        (void)self->startServer();
    }
}

void HttpDemoService::onWifiDown(const WifiDisconnected&, void* ctx)
{
    auto* self = static_cast<HttpDemoService*>(ctx);
    self->ip_[0] = '\0';
    self->stopServer();
}

esp_err_t HttpDemoService::startServer()
{
    if (running_) return ESP_OK;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = CONFIG_EMBED_HTTP_DEMO_PORT;
    cfg.lru_purge_enable = true;
    cfg.max_uri_handlers = 14;
    cfg.stack_size = 6144;
    cfg.uri_match_fn = httpd_uri_match_wildcard;

    const esp_err_t st = http_.start(cfg);
    if (st != ESP_OK) {
        std::snprintf(fail_, sizeof fail_, "httpd start %s", esp_err_to_name(st));
        ESP_LOGE(TAG, "%s", fail_);
        return st;
    }

    const auto reg = [this](const char* path, auto&& fn) -> esp_err_t {
        const esp_err_t r = http_.get(path, std::forward<decltype(fn)>(fn));
        if (r != ESP_OK) {
            std::snprintf(fail_, sizeof fail_, "reg %s", path);
            ESP_LOGE(TAG, "%s -> %s", fail_, esp_err_to_name(r));
        }
        return r;
    };

    esp_err_t r = ESP_OK;
    r = reg("/", [](httpd_req_t* req) -> esp_err_t {
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_send(req, reinterpret_cast<const char*>(kIndexHtmlBytes),
                               static_cast<ssize_t>(kIndexHtmlLen));
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/cat.jpg", [](httpd_req_t* req) -> esp_err_t {
        httpd_resp_set_type(req, "image/jpeg");
        httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=86400");
        return httpd_resp_send(req, reinterpret_cast<const char*>(kCatJpg),
                               static_cast<ssize_t>(kCatJpgLen));
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/api/status", [this](httpd_req_t* req) -> esp_err_t {
        char body[384]{};
        fillStatusJson(body, sizeof body);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/api/led/*", [this](httpd_req_t* req) -> esp_err_t {
        if (!applyLedFromUri(req->uri)) {
            return reply404(req);
        }
        char body[384]{};
        fillStatusJson(body, sizeof body);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/led/*", [this](httpd_req_t* req) -> esp_err_t {
        if (!applyLedFromUri(req->uri)) {
            return reply404(req);
        }
        char page[160]{};
        std::snprintf(page, sizeof page,
                      "<!doctype html><meta charset=utf-8><title>led</title>"
                      "<p>led=%d</p><p><a href=/>home</a> · <a href=/api/status>status</a></p>",
                      led_ ? 1 : 0);
        httpd_resp_set_type(req, "text/html; charset=utf-8");
        return httpd_resp_send(req, page, HTTPD_RESP_USE_STRLEN);
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/ip", [this](httpd_req_t* req) -> esp_err_t {
        const char* ip = ip_[0] ? ip_ : "0.0.0.0";
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_send(req, ip, HTTPD_RESP_USE_STRLEN);
    });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    r = reg("/*", [](httpd_req_t* req) -> esp_err_t { return reply404(req); });
    if (r != ESP_OK) {
        stopServer();
        return r;
    }

    running_ = true;
    fail_[0] = '\0';
    ESP_LOGI(TAG, "listening http://%s:%d/", ip_[0] ? ip_ : "0.0.0.0",
             CONFIG_EMBED_HTTP_DEMO_PORT);
    return ESP_OK;
}

void HttpDemoService::stopServer()
{
    if (!running_ && !http_.isRunning()) return;
    http_.stop();
    running_ = false;
}

void HttpDemoService::applyLed(bool on)
{
    // Logical LED flag (JSON / HTML). Hardware strips stay under the `led` applet.
    led_ = on;
}

bool HttpDemoService::applyLedFromUri(const char* uri)
{
    if (std::strstr(uri, "/on")) {
        applyLed(true);
        return true;
    }
    if (std::strstr(uri, "/off")) {
        applyLed(false);
        return true;
    }
    if (std::strstr(uri, "/toggle")) {
        applyLed(!led_);
        return true;
    }
    return false;
}

void HttpDemoService::fillStatusJson(char* out, size_t cap) const
{
    char ssidEsc[64]{};
    wifi_ap_record_t ap{};
    const bool assoc = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
    jsonEscapeSsid(ssidEsc, sizeof ssidEsc, assoc ? reinterpret_cast<const char*>(ap.ssid) : "");

    int8_t rssi = assoc ? ap.rssi : 0;
    uint8_t channel = assoc ? ap.primary : 0;
#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
    if (auto* bridge = ServiceRegistry::instance().getService<WifiBridgeService>()) {
        if (bridge->connected()) {
            rssi = bridge->rssi();
        }
    }
#endif

    const uint32_t uptime =
        static_cast<uint32_t>(esp_timer_get_time() / 1000000LL);
    std::snprintf(out, cap,
                  "{\"ssid\":\"%s\",\"ip\":\"%s\",\"led\":%d,\"associated\":%d,"
                  "\"rssi\":%d,\"channel\":%u,\"uptime\":%lu,\"heapFree\":%lu}",
                  ssidEsc, ip_, led_ ? 1 : 0, assoc ? 1 : 0, static_cast<int>(rssi),
                  static_cast<unsigned>(channel), static_cast<unsigned long>(uptime),
                  static_cast<unsigned long>(esp_get_free_heap_size()));
}

namespace {

std::string httpManifest()
{
    return R"({"kind":"builtin","title":"HTTP demo","abi":1,)"
           R"("description":"STM32-like /api/status /api/led /ip demo server"})";
}

applet::Capability* resolveHttp()
{
    return ServiceRegistry::instance().getService<HttpDemoService>();
}

constexpr applet::CapabilityDef kHttp{"http", applet::Role::Normal, "1.0.0", nullptr, nullptr,
                                      httpManifest, 12288, applet::Backend::Service, false,
                                      resolveHttp};

} // namespace

void registerHttpDemoApplet(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_HTTP_DEMO) && CONFIG_EMBED_HTTP_DEMO
    (void)rt.addCapability(kHttp);
#else
    (void)rt;
#endif
}

} // namespace embed
