# embed-framework

**C++20 device firmware framework for ESP-IDF ≥ 5.5 (ESP32-S3)** — service-oriented runtime, dual cloud transport (MQTT / CoAP), and an applet model with a shared **UART / RPC operator console**.

Version **1.2.0**: builtins (metrics, OTA, LED, transports), **uart** + **rpc** console applets (same `!` command set), SPIFFS `/storage`, feature reporting for Cogitor IoT Platform.

Full API walkthrough: **[Developer Manual](docs/embed-framework-manual.md)**.  
Contracts: **[Applets spec](docs/iot-platform-embed-applets-spec.md)** · **[MQTT protocol](docs/iot-platform-mqtt-spec.md)**.

---

## What this solves

| Need | Approach |
|------|----------|
| Structured firmware | Fixed-size `ServiceRegistry`, Signal/Slot on a dedicated event loop, CRTP state machines |
| Cloud path | First-class **Cogitor IoT** SDK (`cogitor_iot`); optional Alibaba Cloud / ThingsBoard |
| Bandwidth / NAT | **MQTT** or **CoAP/DTLS-PSK** — one active transport at a time, switchable at runtime |
| Field ops without OTA | **uart** / **rpc** applets share one line protocol (`!PING`, `!APPS`, `!START`, `!PUT`, …) |
| Secrets that survive OTA | NVS `fctry` + SoftAP / STA config portal; Secure Boot + flash encryption friendly |

---

## Architecture

```
main/                     Product wiring only
components/
  embed/                  Service, Registry, EventLoop, Signal/Slot, StateMachine, crypto
  embed_core/             WifiService, MqttService, MetricsService, NvsStore, device settings
  embed_extra/            Camera, MJPEG, WS2812 LED strip
  embed_applet/           Applet Runtime, builtins, Console, uart + rpc applets, SPIFFS
  embed_coap/             CoAP/DTLS-PSK client (CONFIG_EMBED_APPLET_COAP)
  cogitor_iot/            Cogitor IoT Platform device SDK
  alicloud_* / thingsboard/  Alternate cloud providers
third_party/              Vendored upstream (libcoap) via EXTRA_COMPONENT_DIRS
```

### Runtime model

1. `embed::EventLoop::instance().init()`
2. Init flash / NVS; load credentials that outlive MQTT (`static` in `app_main`)
3. `registry.createService<T>(...)` for each service
4. `registry.startAll()` — connect `Slot`s inside `start()`
5. Mount SPIFFS, register builtins, `Runtime::bootstrap(transportPref)`
6. Idle `app_main`; work runs on `embed_evt` and FreeRTOS tasks

Messages posted through `Signal` must be trivially copyable, standard layout, `sizeof ≤ EMBED_MAX_EVENT_DATA_SIZE` (default **1600**).

---

## Applets

| Kind | Examples | Notes |
|------|----------|-------|
| **Builtin** | `mqtt`, `coap`, `metrics`, `ota`, `led` | Factories in firmware; lifecycle via RPC `applet` |
| **Transport** | `mqtt`, `coap` | Exactly one active; `applet` / `transport.set` |
| **Console** | `uart`, `rpc` | Same command protocol; uart over serial, rpc over Cogitor `cmd` |

### Feature reporting

```json
{
  "features": ["applets", "transport-mqtt", "transport-coap", "uart", "cmd"],
  "transport": { "active": "coap", "available": ["mqtt", "coap"] },
  "apps": { "coap": "running", "metrics": "running", "uart": "running", "rpc": "running" }
}
```

### Console protocol (uart ≡ rpc)

Lines starting with `!` (case-insensitive command word):

| Command | Effect |
|---------|--------|
| `!PING` | `!OK PONG` |
| `!LS flash [dir]` | List SPIFFS under `/storage` |
| `!PUT flash <path> <size> <crc32>` / `!D` / `!END` / `!ABORT` | Chunked file write |
| `!RM flash <path>` | Remove file |
| `!APPS` | `name=state,…` |
| `!START` / `!STOP` | Applet lifecycle (protected names refused on console) |
| `!BOOT [normal\|safe]` | Boot-mode status |
| `!REBOOT` | Restart (uart only; refused on RPC `cmd`) |

**RPC `cmd`**: `{ "line": "APPS" }` → `{ "reply": "!OK …\n" }` (requires `rpc` applet running).  
**RPC `applet` `install-*`**: maps to the same `!PUT` / `!D` / `!END` / `!ABORT` transfer path.

---

## Quick start

```bash
idf.py set-target esp32s3
idf.py menuconfig    # Embed Framework + Embed Applets + Cogitor IoT
idf.py build flash monitor
```

### Menuconfig (Embed Applets)

`CONFIG_EMBED_APPLET_{MQTT,COAP,METRICS,OTA,UART,RPC}` — disable unused modules to cut flash/RAM.

### PSRAM

`sdkconfig.defaults` assumes **octal** PSRAM (ESP32-S3-WROOM-1-**N8R8**). Wrong mode aborts before `app_main`. Keep `CONFIG_SPIRAM_IGNORE_NOTFOUND`.

### Secrets

First boot seeds NVS **`fctry`** from local `sdkconfig` (gitignored). Commit only `sdkconfig.defaults` placeholders.

---

## Storage & partitions

Default table: **`partitions_ota.csv`** (16 MB, Secure Boot–compatible).

| Partition | Role |
|-----------|------|
| `ota_0` / `ota_1` | Dual app slots |
| `storage` | **SPIFFS** at `/storage` — console file ops (`!LS` / `!PUT`). **Not** flash-encrypted |
| `fctry` | Device credentials NVS |
| `nvs_key` | NVS encryption keys |

> SPIFFS cannot mount on a flash-encrypted partition. App / otadata stay encrypted; `storage` stays plaintext SPIFFS.

---

## Config portal / factory reset

| Trigger | Effect |
|---------|--------|
| Hold **BOOT** ~3 s | Wipe `fctry`, SoftAP `embed-*` |
| **EN/RST** ×3 | Same |
| RPC `factory_reset` `{ "confirm": true }` | Wipe + reboot into AP |
| RPC `config_portal` | AP without wipe |
| Web Save / RPC `import_credentials` | Write `fctry`, reboot STA |

---

## Components

| Component | Role |
|-----------|------|
| [embed](components/embed/) | Core framework |
| [embed_core](components/embed_core/) | Wi‑Fi, MQTT, metrics, settings |
| [embed_applet](components/embed_applet/) | Runtime, console, uart/rpc |
| [embed_coap](components/embed_coap/) | CoAP/DTLS client |
| [cogitor_iot](components/cogitor_iot/) | Cogitor device SDK |
| embed_extra | Camera / MJPEG / WS2812 |
| alicloud_* / [thingsboard](components/thingsboard/) | Alternate clouds |

---

## Tests & docs

```bash
cmake -S host_test -B host_test/build
cmake --build host_test/build
ctest --test-dir host_test/build --output-on-failure
```

| Doc | Contents |
|-----|----------|
| [Developer Manual](docs/embed-framework-manual.md) | Components, API |
| [architecture.md](docs/architecture.md) | Layering, events |
| [iot-platform-mqtt-spec.md](docs/iot-platform-mqtt-spec.md) | Cogitor MQTT |
| [iot-platform-embed-applets-spec.md](docs/iot-platform-embed-applets-spec.md) | Applets + CoAP |
| [ota.md](docs/ota.md) | OTA flow |
| [testing.md](docs/testing.md) / [ci.md](docs/ci.md) | Tests & CI |

Agent skills: `.cursor/skills/embed-framework`, `embed-new-service`, `embed-new-component`.
