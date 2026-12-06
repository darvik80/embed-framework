# embed-framework

**C++20 device firmware for ESP-IDF ≥ 5.5 (ESP32-S3)** — service-oriented runtime, dual cloud transport (MQTT / CoAP), and an **applet** face for lifecycle and config over Cogitor IoT Platform.

**1.2.0** — applets as operator UI over existing services: `iot` (NTP / logs / metrics), transports, OTA, LED, shared **uart** + **rpc** console, SPIFFS `/storage`.

| Doc | Role |
|-----|------|
| **[Developer Manual](docs/embed-framework-manual.md)** | API & component walkthrough |
| **[Applets + CoAP contract](docs/iot-platform-embed-applets-spec.md)** | Device ↔ platform |
| **[MQTT protocol](docs/iot-platform-mqtt-spec.md)** | Short topics v1 |
| **[architecture.md](docs/architecture.md)** | Framework internals |

---

## What this solves

| Need | Approach |
|------|----------|
| Structured firmware | Fixed-size `ServiceRegistry`, Signal/Slot on `embed_evt`, CRTP state machines |
| Cloud | **Cogitor IoT** (`cogitor_iot`); optional Alibaba / ThingsBoard |
| Bandwidth / NAT | **MQTT** *or* **CoAP/DTLS-PSK** — one transport active; switch via RPC |
| Field ops without full OTA | uart/rpc console (`!PING`, `!APPS`, `!PUT`, …) + applet config |
| Secrets across OTA | NVS `fctry` + SoftAP/STA portal; Secure Boot + flash encryption friendly |

---

## Architecture

### Two faces, one runtime

Applets are **not** a second stack. Services remain the always-wired mechanics; applets are the **operator lifecycle/config façade** (platform UI, `applet` RPC, uart/rpc console). Builtin instances always exist after boot; `start`/`stop` = enable/disable. Roles: `Normal` (toggle), `Transport` (`transport.set`), `Core` (`iot`, always on).

![Architecture layers: Platform, Applets, Services, ESP-IDF](docs/images/architecture-layers.png)

| Layer | Lives in | Job |
|-------|----------|-----|
| Infra | `embed`, `embed_core` | EventLoop, Wi‑Fi, NVS, Metrics collection |
| Transport | `MqttService` / `embed_coap` | Bytes on the wire; one session |
| Cloud client | `cogitor_iot` `IotService` | Topics/RPC/attrs/telemetry mapping |
| Feature gates | applet **`iot`** (Core) | NTP, logs, metrics, OTA enable |
| Optional HW | `led` | WS2812 strip |
| Console | `uart`, `rpc` | Same `!` line protocol |

### Component tree

```
main/                     Product wiring (create services, seed creds, bootstrap applets)
components/
  embed/                  Service, Registry, EventLoop, Signal/Slot, StateMachine, crypto
  embed_core/             Wifi, MetricsService, NvsStore, device settings
  embed_mqtt/             MqttService + MqttCredentials
  embed_coap/             CoAP client (libcoap)
  embed_http_client/      HttpClient (OTA GET)
  embed_http_server/      HttpServer (portal / MJPEG)
  embed_extra/            Camera, MJPEG, WS2812
  embed_applet/           Runtime, Console, uart + rpc applets, SPIFFS mount
  embed_coap/             CoAP/DTLS-PSK (CONFIG_EMBED_APPLET_COAP)
  cogitor_iot/            Device SDK + IotApplet + transports + portal + OTA
  alicloud_* / thingsboard/
third_party/              libcoap (EXTRA_COMPONENT_DIRS)
```

### Boot sequence

![Boot: EventLoop, NVS, services, applet bootstrap, connect](docs/images/seq-boot.png)

### Transport switch

Exactly one of `mqtt` / `coap` runs. RPC `applet` `transport.set` replies `scheduled`, then **reboots** (~400 ms) so the old transport is fully torn down; boot reads NVS and starts only the chosen one.

![Transport switch: persist NVS then reboot](docs/images/seq-transport-switch.png)

### `iot` applet and cloud features

`IotService` always owns the session. Applet **`iot`** gates optional cloud features in two layers:

1. **Compile-time** (menuconfig → Cogitor IoT → iot applet features): `COGITOR_IOT_NTP` / `LOGS` / `METRICS` / `OTA` / `ATTRS` → macros `COGITOR_IOT_HAS_*` in `iot_features.hpp`. Disabled = no service / path in image, key absent from `manifest.properties`.
2. **Runtime** (NVS `applets` / `iot_cfg`, RPC `config-set`) — only for keys built in:

| Key | Type | Default | Needs | Effect |
|-----|------|---------|-------|--------|
| `ntpEnabled` | bool | true | `IOT_NTP` | NTP on connect + resync |
| `logsEnabled` | bool | true | `IOT_LOGS` | Upload device logs |
| `logLevel` | enum | `info` | `IOT_LOGS` | `error`…`verbose` upload floor |
| `metricsEnabled` | bool | true | `IOT_METRICS` | Collect + publish system metrics |
| `metricsPeriodS` | number | 10 | `IOT_METRICS` | Period seconds (1…3600) |
| `otaEnabled` | bool | true | `IOT_OTA` | Accept platform OTA |
| `attrsEnabled` | bool | true | `IOT_ATTRS` | Desired attribute request + updates (reported always) |

### LED ownership + garland

- **`led`** applet owns strips: start registers `led_attach` / `set_led` / …; stop `detachAll` + unregisters RPC. Dependents hold `refs`.
- **`garland`** (`dependsOn: led`) runs effects on-device (config aligned with platform plugin `led-garland`: strips, mode, effect, interval_ms, quiet/active, …). Platform drives via `applet` `config-set` / enable — not per-frame RPC.

`iot` is always-on (`Role::Core`) — `applet` `stop`/`destroy` return `409 always on`. Platform UI must build the form from `manifest.properties`, not a hardcoded key list. No separate `ota` / `metrics` / `ntp` / `logs` applet.

![iot config-set applies NTP, log, and metrics gates](docs/images/seq-iot-config.png)

### Console (uart ≡ rpc)

Shared line protocol in `embed::applet::Console`:

| Command | Effect |
|---------|--------|
| `!PING` | `!OK PONG` |
| `!LS flash [dir]` | List under `/storage` |
| `!PUT` / `!D` / `!END` / `!ABORT` | Chunked file write (CRC-32) |
| `!RM flash <path>` | Remove |
| `!APPS` | `name=state,…` |
| `!START` / `!STOP` | Lifecycle (iot/uart/rpc/transports refused on console) |
| `!BOOT` / `!REBOOT` | Boot status; reboot **uart only** |

- **uart** — bytes on UART (default UART0).
- **rpc** — Cogitor method `cmd` `{ "line": "APPS" }` → `{ "reply": "!OK …" }` (filtered: no reboot/streaming). File transfer: `applet` `install-*` → same `!PUT`/`!D`/`!END`/`!ABORT`.

### Feature reporting

On connect the device publishes reported attrs used by the UI:

```json
{
  "features": ["applets", "rpc", "uart"],
  "transport": { "active": "mqtt", "available": ["mqtt", "coap"] },
  "apps": {
    "iot": "enabled",
    "mqtt": "enabled",
    "coap": "disabled",
    "led": "enabled",
    "uart": "enabled",
    "rpc": "enabled"
  }
}
```

### Runtime / messages

1. `EventLoop::init()` → NVS → create services → **`startAll()`**
2. Mount SPIFFS, register factories, `Runtime::bootstrap(transportPref)` (applets after services — LED attach needs `LedStripService` started)
3. `registerAppletRpc` + `registerDeviceRpc`; work on `embed_evt` + FreeRTOS tasks; `app_main` idle

`Signal` payloads: trivially copyable, standard layout, `sizeof ≤ EMBED_MAX_EVENT_DATA_SIZE` (default **1600**). Prefer POD / `embed::string<N>`; bulk data → dedicated queue, not multi-subscriber Signals.

---

## Quick start

```bash
idf.py set-target esp32s3
idf.py menuconfig    # Embed Framework + Embed Applets + Cogitor IoT
idf.py build flash monitor
```

Secure Boot + flash encryption: sign the app; flash app (and encrypted partition table when required) with `--encrypt`. Hold **BOOT** for intentional factory reset — RST bursts from USB flash no longer wipe `fctry`. Portal recovery: SoftAP **Restore backup**, or UART `!RESTORE` while portal is up (keeps PC on home Wi‑Fi).

### Menuconfig (Embed Applets)

`CONFIG_EMBED_APPLET_{MQTT,COAP,METRICS,OTA,UART,RPC}` — METRICS still builds `MetricsService` + bridge; runtime gate is `iot` config.

### PSRAM / secrets

`sdkconfig.defaults` assumes **octal** PSRAM (N8R8). Keep `CONFIG_SPIRAM_IGNORE_NOTFOUND`. First boot seeds **`fctry`** from local `sdkconfig` (gitignored). Commit only placeholders in `sdkconfig.defaults`.

---

## Storage & partitions

`partitions_ota.csv` (16 MB, Secure Boot–compatible):

| Partition | Role |
|-----------|------|
| `ota_0` / `ota_1` | Dual app |
| `storage` | **SPIFFS** `/storage` — console files. **Not** flash-encrypted |
| `fctry` | Credentials NVS |
| `nvs_key` | NVS encryption keys |

SPIFFS cannot mount on an encrypted data partition; app/otadata may stay encrypted.

---

## Config portal

| Trigger | Effect |
|---------|--------|
| Hold **BOOT** ~3 s | Wipe `fctry`, SoftAP |
| RPC `factory_reset` / `config_portal` | Wipe+AP / AP without wipe |
| SoftAP **Restore backup** / UART `!RESTORE` | Restore last backup, clear portal flag |
| Web Save / `import_credentials` | Write `fctry`, reboot STA |

---

## Components

| Component | Role |
|-----------|------|
| [embed](components/embed/) | Framework core |
| [embed_core](components/embed_core/) | Wi‑Fi, MQTT, metrics, settings |
| [embed_applet](components/embed_applet/) | Runtime, console, uart/rpc |
| [embed_coap](components/embed_coap/) | CoAP/DTLS |
| [cogitor_iot](components/cogitor_iot/) | Cloud SDK + `IotApplet` |
| embed_extra | Camera / MJPEG / WS2812 |
| alicloud_* / [thingsboard](components/thingsboard/) | Alternate clouds |

---

## Tests

```bash
cmake -S host_test -B host_test/build
cmake --build host_test/build
ctest --test-dir host_test/build --output-on-failure
```

See [host_test/README.md](host_test/README.md), [docs/testing.md](docs/testing.md), [docs/ci.md](docs/ci.md).

Agent skills: `.cursor/skills/embed-framework`, `embed-new-service`, `embed-new-component`.
