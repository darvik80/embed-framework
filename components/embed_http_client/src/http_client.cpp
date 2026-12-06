#include "embed_http_client/http_client.hpp"

#include "esp_crt_bundle.h"
#include "esp_log.h"

namespace embed {

static constexpr char TAG[] = "HttpClient";

esp_err_t HttpClient::openGet(const GetConfig& cfg)
{
    close();
    if (!cfg.url || !cfg.url[0]) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_http_client_config_t httpCfg = {};
    httpCfg.url = cfg.url;
    httpCfg.timeout_ms = cfg.timeoutMs;
    httpCfg.buffer_size = cfg.bufferSize;
    httpCfg.keep_alive_enable = true;
    if (cfg.useCrtBundle) {
        httpCfg.crt_bundle_attach = esp_crt_bundle_attach;
    } else if (cfg.certPem && cfg.certPemLen > 0) {
        httpCfg.cert_pem = cfg.certPem;
        httpCfg.cert_len = cfg.certPemLen;
    }

    handle_ = esp_http_client_init(&httpCfg);
    if (!handle_) {
        ESP_LOGE(TAG, "esp_http_client_init failed");
        return ESP_FAIL;
    }

    esp_err_t err = esp_http_client_open(handle_, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "open failed: %s", esp_err_to_name(err));
        close();
        return err;
    }

    contentLength_ = esp_http_client_fetch_headers(handle_);
    statusCode_ = esp_http_client_get_status_code(handle_);
    if (statusCode_ < 200 || statusCode_ >= 300) {
        ESP_LOGE(TAG, "HTTP status %d", statusCode_);
        close();
        return ESP_FAIL;
    }
    return ESP_OK;
}

int HttpClient::read(char* buf, size_t cap)
{
    if (!handle_ || !buf || cap == 0) {
        return -1;
    }
    return esp_http_client_read(handle_, buf, static_cast<int>(cap));
}

void HttpClient::close()
{
    if (handle_) {
        esp_http_client_close(handle_);
        esp_http_client_cleanup(handle_);
        handle_ = nullptr;
    }
    contentLength_ = -1;
    statusCode_ = 0;
}

} // namespace embed
