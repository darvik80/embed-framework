# embed_mqtt

`MqttService` + `MqttCredentials` over esp-mqtt. Depends on `embed_core` (WiFi signals).

```cpp
#include "embed_mqtt/mqtt_service.hpp"
registry.createService<embed::MqttService>(creds);
```

Menuconfig: **Embed Framework — MQTT Configuration**.
