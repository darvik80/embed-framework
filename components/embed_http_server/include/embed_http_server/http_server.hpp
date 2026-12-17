#pragma once

#include "esp_err.h"
#include "esp_http_server.h"

#include <concepts>
#include <memory>
#include <utility>
#include <vector>

namespace embed {

/// Thin RAII wrapper over `esp_http_server` (config portal, MJPEG, demos).
/// Owns lifecycle; supports both raw `httpd_uri_t` and C++20 capturing lambdas.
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

    /// Raw IDF handler registration (portal / MJPEG style).
    esp_err_t registerUri(const httpd_uri_t& uri);

    /// Register a C++20 callable (capturing lambda OK). Lives until `stop()`.
    template <class F>
        requires std::invocable<F&, httpd_req_t*> &&
                 std::same_as<std::invoke_result_t<F&, httpd_req_t*>, esp_err_t>
    esp_err_t on(const char* uri, httpd_method_t method, F&& fn)
    {
        if (!handle_) {
            return ESP_ERR_INVALID_STATE;
        }
        auto slot = std::make_unique<FnSlot<std::decay_t<F>>>(std::forward<F>(fn));
        const httpd_uri_t u{
            .uri = uri,
            .method = method,
            .handler = &HttpServer::dispatch,
            .user_ctx = slot.get(),
        };
        const esp_err_t err = httpd_register_uri_handler(handle_, &u);
        if (err != ESP_OK) {
            return err;
        }
        slots_.push_back(std::move(slot));
        return ESP_OK;
    }

    template <class F>
        requires std::invocable<F&, httpd_req_t*> &&
                 std::same_as<std::invoke_result_t<F&, httpd_req_t*>, esp_err_t>
    esp_err_t get(const char* uri, F&& fn)
    {
        return on(uri, HTTP_GET, std::forward<F>(fn));
    }

    template <class F>
        requires std::invocable<F&, httpd_req_t*> &&
                 std::same_as<std::invoke_result_t<F&, httpd_req_t*>, esp_err_t>
    esp_err_t post(const char* uri, F&& fn)
    {
        return on(uri, HTTP_POST, std::forward<F>(fn));
    }

    [[nodiscard]] httpd_handle_t handle() const { return handle_; }
    [[nodiscard]] bool isRunning() const { return handle_ != nullptr; }

private:
    struct Slot {
        virtual ~Slot() = default;
        virtual esp_err_t call(httpd_req_t* req) = 0;
    };

    template <class F>
    struct FnSlot final : Slot {
        explicit FnSlot(F&& f) : fn(std::move(f)) {}
        explicit FnSlot(const F& f) : fn(f) {}
        esp_err_t call(httpd_req_t* req) override { return fn(req); }
        F fn;
    };

    static esp_err_t dispatch(httpd_req_t* req);

    httpd_handle_t handle_ = nullptr;
    std::vector<std::unique_ptr<Slot>> slots_;
};

} // namespace embed
