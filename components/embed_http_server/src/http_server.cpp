#include "embed_http_server/http_server.hpp"

#include "esp_log.h"

namespace embed {

static constexpr char TAG[] = "HttpServer";

esp_err_t HttpServer::start(const httpd_config_t& cfg)
{
    if (handle_) {
        return ESP_ERR_INVALID_STATE;
    }
    httpd_config_t copy = cfg;
    esp_err_t err = httpd_start(&handle_, &copy);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        handle_ = nullptr;
    }
    return err;
}

esp_err_t HttpServer::startOnPort(uint16_t port)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = port;
    cfg.ctrl_port = static_cast<uint16_t>(port + 1);
    return start(cfg);
}

esp_err_t HttpServer::stop()
{
    if (!handle_) {
        return ESP_OK;
    }
    esp_err_t err = httpd_stop(handle_);
    handle_ = nullptr;
    return err;
}

esp_err_t HttpServer::registerUri(const httpd_uri_t& uri)
{
    if (!handle_) {
        return ESP_ERR_INVALID_STATE;
    }
    return httpd_register_uri_handler(handle_, &uri);
}

} // namespace embed
