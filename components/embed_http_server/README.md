# embed_http_server

Thin `embed::HttpServer` over `esp_http_server` (config portal, MJPEG, demos).

```cpp
#include "embed_http_server/http_server.hpp"

embed::HttpServer http;
http.start(cfg);

// C++20 capturing lambdas
http.get("/api/status", [this](httpd_req_t* req) -> esp_err_t {
    // ...
    return ESP_OK;
});

// or raw IDF handlers
http.registerUri(uri);
```

App demos (STM32-like `/api/status`, `/api/led`, `/ip`) live in `main/http_demo_service.*`, not here.
