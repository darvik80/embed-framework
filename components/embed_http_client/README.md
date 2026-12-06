# embed_http_client

Thin `embed::HttpClient` over `esp_http_client` for streaming HTTPS GET (OTA).

```cpp
#include "embed_http_client/http_client.hpp"
embed::HttpClient http;
http.openGet({.url = url, .useCrtBundle = true});
```
