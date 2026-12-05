# embed-framework

**C++20 device firmware framework for ESP-IDF ≥ 5.5 (ESP32-S3)** — service-oriented runtime, dual cloud transport (MQTT / CoAP), and an applet model that lets operators install and edit Lua or WASM scripts on a live device through Cogitor IoT Platform.

Version **1.2.0** focuses on applets: builtins (metrics, OTA, LED, transports), script engines (Lua / Wasm3), feature reporting for the platform UI, and a FAT-backed `/storage` volume that works with flash encryption.

Full API walkthrough: **[Developer Manual](docs/embed-framework-manual.md)**.  
Device ↔ platform contracts: **[Applets spec](docs/iot-platform-embed-applets-spec.md)** · **[Script editor spec](docs/iot-platform-script-editor-spec.md)** · **[MQTT protocol](docs/iot-platform-mqtt-spec.md)**.

---

## What this solves

Shipping an ESP32 product usually means wiring Wi‑Fi, MQTT, OTA, metrics, and a config story by hand — then discovering that field updates need something lighter than a full firmware flash. **embed-framework** gives you:

| Need | Approach |
|------|----------|
| Structured firmware | Fixed-size `ServiceRegistry`, Signal/Slot on a dedicated event loop, CRTP state machines |
| Cloud path | First-class **Cogitor IoT** SDK (`cogitor_iot`); optional Alibaba Cloud / ThingsBoard |
| Bandwidth / NAT | **MQTT** or **CoAP/DTLS-PSK** — one active transport at a time, switchable at runtime |
| Field logic without OTA | **Script applets** (Lua / WASM) installed to encrypted FAT storage; edit via platform RPC |
| Secrets that survive OTA | NVS `fctry` + SoftAP / STA config portal; Secure Boot + flash encryption friendly |

The default `main/` demo boots Cogitor: Wi‑Fi → preferred transport → device info / attributes → applet runtime → RPC catalog.

---

## Architecture

```
main/                     Product wiring only (create services, seed credentials)
components/
  embed/                  Service, Registry, EventLoop, Signal/Slot, StateMachine, crypto
  embed_core/             WifiService, MqttService, MetricsService, NvsStore, device settings
  embed_extra/            Camera, MJPEG, WS2812 LED strip
  embed_applet/           Applet Runtime, builtins, script install/source, ScriptBridge
  embed_coap/             CoAP/DTLS-PSK client (menuconfig: CONFIG_EMBED_APPLET_COAP)
  embed_lua/              Lua 5.4 script engine (CONFIG_EMBED_APPLET_LUA)
  embed_wasm/             Wasm3 script engine (CONFIG_EMBED_APPLET_WASM)
  cogitor_iot/            Cogitor IoT Platform device SDK (MQTT + CoAP transports, portal, OTA)
  alicloud_* / thingsboard/  Alternate cloud providers
third_party/              Vendored upstream (libcoap, lua54, wasm3) via EXTRA_COMPONENT_DIRS
```

Dependencies point **downward**. Cloud SDKs consume `embed_core` and implement credentials; they are not required by `embed` itself.

### Runtime model

1. `embed::EventLoop::instance().init()`
2. Init flash / NVS; load credentials that **outlive** MQTT (`static` in `app_main`, seed from Kconfig into `fctry` on first boot)
3. `registry.createService<T>(...)` for each service
4. `registry.startAll()` — peers exist; connect `Slot`s inside `start()`
5. Mount applet storage, register builtins / script adopters, `Runtime::bootstrap(transportPref)`
6. Idle `app_main`; work runs on `embed_evt` and FreeRTOS tasks

### Messages (Signal / Slot)

Types posted through `Signal` must satisfy `embed::Message`:

- trivially copyable, standard layout
- `sizeof(T) ≤ EMBED_MAX_EVENT_DATA_SIZE` (default **1600**)

Prefer POD and `embed::string<N>`. Do **not** put owning buffers (camera frames, heap pointers) in multi-subscriber Signals — use a FreeRTOS queue with an explicit reclaim contract. Keep Slot handlers short; blocking TLS / OTA / large FS work belongs on a dedicated task.

### Config knobs (`embed/config.hpp`)

| Macro | Default | Meaning |
|-------|---------|---------|
| `EMBED_MAX_SERVICES` | 16 | Registry slots |
| `EMBED_SERVICE_SIZE` | 512 | Max bytes per service object (large state → heap) |
| `EMBED_MAX_CONNECTIONS` | 64 | Signal/Slot connection pool |
| `EMBED_EVENT_TASK_STACK_SIZE` | 8192 | `embed_evt` stack |
| `EMBED_EVENT_QUEUE_SIZE` | 32 | Event queue depth |
| `EMBED_EVENT_POST_TIMEOUT_MS` | 100 | Post wait; drop + log on timeout |
| `EMBED_MAX_EVENT_DATA_SIZE` | 1600 | Max `Message` size |
| `EMBED_THREAD_SAFE` | 1 | Mutexes on registry / connection pool |

---

## Applets (1.2.0)

An **applet** is a named unit the platform can list, start/stop, and (for scripts) install or edit.

| Kind | Examples | Lifecycle |
|------|----------|-----------|
| **Builtin** | `mqtt`, `coap`, `metrics`, `ota`, `led`, `lua`, `wasm` engines | Factories in firmware; create/destroy via RPC `applet` |
| **Transport builtin** | `mqtt`, `coap` | Exactly **one** active; switch with `applet` / `transport.set` |
| **Script** | user `hello`, `thermo`, … | Stored under `/storage/apps/<name>/`; Lua `main.lua` or WASM `main.wasm` |

### Feature reporting

On connect the device publishes **reported** attributes the UI uses for gating:

```json
{
  "features": [
    "applets",
    "transport-mqtt",
    "transport-coap",
    "script",
    "lang:lua",
    "lang:wasm"
  ],
  "script": { "langs": ["lua", "wasm"], "editable": true },
  "transport": { "active": "coap", "available": ["mqtt", "coap"] },
  "apps": { "coap": "running", "metrics": "running", "hello": "stopped" }
}
```

| Feature | UI meaning |
|---------|------------|
| `applets` | Show Applets tab |
| `script` | Enable script editor / New script |
| `lang:lua` / `lang:wasm` | Language selector |
| `transport-*` | Allowed transports |

Modules are compiled in via **Embed Applets** menuconfig (`CONFIG_EMBED_APPLET_{MQTT,COAP,METRICS,OTA,LUA,WASM}`). Disabled modules do not appear in `features` / `apps` / `transport.available`.

### Dual transport

| | MQTT | CoAP |
|---|------|------|
| Uplink | publish | POST `/v1/…` |
| Downlink | subscribe | Observe (`/v1/r/cmd`, `/v1/a/upd`, `/v1/o/upd`) |
| Presence | session + LWT | heartbeat `POST /v1/s` |
| Auth | access token | DTLS-PSK (`dtls.psk`, identity `{product}.{device}`) |

Only one transport applet runs at a time. Preference is persisted in NVS (`applets`). RPC and script host APIs are the same on both paths once the session is healthy.

### Script ABI (host)

Lua (`embed.*`) and WASM (`env.*`) share host hooks wired by `cogitor_iot`:

- log, `publish_telemetry`, `report_attr`
- `on_attr` / desired fan-out via `ScriptBridge`
- `rpc_register` → dynamic device RPC
- timers (`every` on Lua; `start`/`tick` on WASM)

Editor path (no CDN required): RPC `applet` actions `source-get` · `source-begin` · `source-chunk` · `source-commit` · `source-abort` (chunked base64, SHA-256). Spec: [iot-platform-script-editor-spec.md](docs/iot-platform-script-editor-spec.md).

Examples: `examples/applets/hello-lua`, `examples/applets/hello-wasm`.

---

## Quick start

```bash
idf.py set-target esp32s3
idf.py menuconfig    # Embed Framework + Embed Applets + Cogitor IoT
idf.py build flash monitor
```

On Windows (PowerShell), use the same `idf.py` commands after `export.ps1`. With **Secure Boot + flash encryption**, sign the app and flash with `--encrypt` (partition table at `0x10000` must also be written encrypted when flash encryption is enabled).

### Menuconfig map

| Path | Keys |
|------|------|
| Embed Framework — WiFi | `CONFIG_EMBED_WIFI_*` |
| Embed Framework — Cogitor IoT | `CONFIG_EMBED_COGITOR_IOT_*` (product, device, host, token, TLS, topics) |
| Embed Framework — MQTT / Metrics | `CONFIG_EMBED_MQTT_*`, `CONFIG_EMBED_METRICS_*` |
| Embed Applets | `CONFIG_EMBED_APPLET_{MQTT,COAP,METRICS,OTA,LUA,WASM}` |
| Embed Framework — Config Portal | SoftAP / STA HTTP, BOOT / RST burst |

### PSRAM

`sdkconfig.defaults` assumes **octal** PSRAM (ESP32-S3-WROOM-1-**N8R8** / Freenove CAM). Wrong mode (`quad` on an R8 module, or SPIRAM on a board with no `R`) aborts in `cpu_start` **before** `app_main`, so OTA crash-loop rollback never runs. Set Octal / Quad / disable SPIRAM to match the module; keep `CONFIG_SPIRAM_IGNORE_NOTFOUND` so a mismatch does not brick boot.

### Secrets

First boot seeds NVS partition **`fctry`** from local `sdkconfig` (gitignored). Later OTA / USB flash keep Wi‑Fi and Cogitor token on device. Commit only `sdkconfig.defaults` (placeholders, no real access tokens).

Cogitor MQTT auth:

```
client_id = username = {product_id}.{device_id}
password  = <access_token>
```

---

## Storage & partitions

Default table: **`partitions_ota.csv`** (16 MB flash, Secure Boot–compatible offset `0x10000`).

| Partition | Role |
|-----------|------|
| `ota_0` / `ota_1` | Dual app slots |
| `otadata` | OTA metadata (encrypted) |
| `storage` | **FAT + wear_levelling**, encrypted — applet scripts under `/storage/apps/` |
| `fctry` | Device credentials NVS (NVS encryption; not flash-encrypted flag) |
| `nvs_key` | NVS encryption keys |

> **Note:** SPIFFS cannot run on a flash-encrypted partition (IDF limitation). Script storage uses FAT/WL. Enable `CONFIG_FATFS_LFN_HEAP` so names like `main.lua` / `manifest.json` work.

Metrics `storageTotalBytes` / `storageUsedBytes` come from the mounted FAT volume when available.

---

## Config portal / factory reset

| Trigger | Effect |
|---------|--------|
| Hold **BOOT** (GPIO 0) ~3 s while running | Wipe `fctry`, SoftAP `embed-*` |
| **EN/RST** ×3 quickly | Same wipe + portal |
| RPC `factory_reset` `{ "confirm": true }` | Wipe + reboot into AP |
| RPC `config_portal` | AP **without** wipe (form prefilled) |
| Web Save / Import JSON / RPC `import_credentials` | Write `fctry`, reboot STA |
| RPC / web `ota_rollback` | Previous OTA slot |
| Crash loop before verify | Bootloader rolls back after failed boots |

On STA, the portal is also at `http://<device-ip>/`.

---

## Components

| Component | Role |
|-----------|------|
| [embed](components/embed/) | Core framework |
| [embed_core](components/embed_core/) | Wi‑Fi, MQTT, metrics, settings |
| [embed_applet](components/embed_applet/) | Applet runtime, install, script source, bridge |
| [embed_coap](components/embed_coap/) | CoAP/DTLS client |
| [embed_lua](components/embed_lua/) | Lua script applets |
| [embed_wasm](components/embed_wasm/) | WASM script applets |
| [cogitor_iot](components/cogitor_iot/) | Cogitor device SDK (transports, RPC, OTA, portal) |
| embed_extra | Camera / MJPEG / WS2812 |
| alicloud_* / [thingsboard](components/thingsboard/) | Alternate clouds |

---

## OTA & MQTT notes

- Use `partitions_ota.csv` and Cogitor OTA (`v1/o/*`). Keep the image `PENDING_VERIFY` until a successful cloud session; call crash-loop rollback early in `app_main`.
- `MqttService` owns reconnect (state machine + timer). esp-mqtt auto-reconnect stays **off**.
- MQTT 5 topic aliases are optional (`CONFIG_EMBED_MQTT_PROTOCOL_5`); disable for brokers without MQTT 5 (e.g. RabbitMQ plugin).

Lab broker notes and Node-RED: [deploy/README.md](deploy/README.md).

---

## Tests & CI

**Host (no flash)** — CI gate:

```bash
cmake -S host_test -B host_test/build
cmake --build host_test/build
ctest --test-dir host_test/build --output-on-failure
```

See [host_test/README.md](host_test/README.md), [docs/testing.md](docs/testing.md), [docs/ci.md](docs/ci.md).

---

## Documentation map

| Doc | Contents |
|-----|----------|
| [Developer Manual](docs/embed-framework-manual.md) | Components, API, examples |
| [architecture.md](docs/architecture.md) | Layering, events, ownership |
| [iot-platform-mqtt-spec.md](docs/iot-platform-mqtt-spec.md) | Cogitor MQTT / short topics v1 |
| [iot-platform-embed-applets-spec.md](docs/iot-platform-embed-applets-spec.md) | Applets + CoAP transport contract |
| [iot-platform-script-editor-spec.md](docs/iot-platform-script-editor-spec.md) | Web editor ↔ `source-*` RPC |
| [ota.md](docs/ota.md) | OTA partitions and flow |
| [testing.md](docs/testing.md) / [ci.md](docs/ci.md) | Tests & CI |
| [TODO.md](TODO.md) | Backlog |

Agent skills (Cursor): `.cursor/skills/embed-framework`, `embed-new-service`, `embed-new-component`.
