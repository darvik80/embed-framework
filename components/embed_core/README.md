# embed_core

Device basics (no protocol stacks):

| Type | Signals / role |
|------|----------------|
| `WifiService` | `onConnected`, `onDisconnected` |
| `MetricsService` | `onMetricsCollected` |
| `NvsStore` | thin NVS helper |
| `device_settings` | WiFi + portal flag + factory reset |
| `firmware_slot` | OTA rollback / crash-loop guard |

Protocol stacks live in sibling components: `embed_mqtt`, `embed_coap`, `embed_http_client`, `embed_http_server`.
