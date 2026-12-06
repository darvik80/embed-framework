#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

namespace embed {

/// Thin RAII wrapper over `esp_http_server` (config portal, MJPEG, …).
/// Handlers stay as `httpd_uri_t` / raw `httpd_*` — this owns lifecycle only.
class HttpServer {
public:
    HttpServer() = default;
    ~HttpServer() { stop(); }

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    /// Start with a copy of `cfg` (port, stack, …). Fails if already running.
    esp_err_t start(const httpd_config_t& cfg);

    /// Convenience: default config with given port.
    esp_err_t startOnPort(uint16_t port);

    esp_err_t stop();

    esp_err_t registerUri(const httpd_uri_t& uri);

    [[nodiscard]] httpd_handle_t handle() const { return handle_; }
    [[nodiscard]] bool isRunning() const { return handle_ != nullptr; }

private:
    httpd_handle_t handle_ = nullptr;
};

} // namespace embed
