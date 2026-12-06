# embed_http_server

Thin `embed::HttpServer` over `esp_http_server` (config portal, MJPEG). Handlers stay as `httpd_uri_t`.

```cpp
#include "embed_http_server/http_server.hpp"
embed::HttpServer http;
http.start(cfg);
http.registerUri(uri);
```
