#pragma once

#include "esp_err.h"
#include "esp_http_client.h"

#include <cstddef>
#include <cstdint>

namespace embed {

/// Thin RAII wrapper over `esp_http_client` for streaming GET downloads
/// (OTA, firmware blobs). Not a full HTTP stack — product code owns URL/TLS policy.
class HttpClient {
public:
    HttpClient() = default;
    ~HttpClient() { close(); }

    HttpClient(const HttpClient&) = delete;
    HttpClient& operator=(const HttpClient&) = delete;

    struct GetConfig {
        const char* url = nullptr;
        int timeoutMs = 30000;
        bool useCrtBundle = true;
        /// Optional PEM CA; ignored when useCrtBundle is true and bundle works.
        const char* certPem = nullptr;
        size_t certPemLen = 0;
        int bufferSize = 4096;
    };

    /// Open HTTP(S) GET; on success call read() until 0, then close().
    esp_err_t openGet(const GetConfig& cfg);

    /// Bytes expected from Content-Length, or -1 if unknown.
    [[nodiscard]] int contentLength() const { return contentLength_; }

    /// HTTP status after openGet (0 if not fetched yet).
    [[nodiscard]] int statusCode() const { return statusCode_; }

    /// Read next chunk into buf. Returns bytes read, 0 on EOF, <0 on error.
    int read(char* buf, size_t cap);

    void close();

    [[nodiscard]] bool isOpen() const { return handle_ != nullptr; }

private:
    esp_http_client_handle_t handle_ = nullptr;
    int contentLength_ = -1;
    int statusCode_ = 0;
};

} // namespace embed
