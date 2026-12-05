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

Applets are **not** a second stack. Services remain the always-wired mechanics; applets are the **operator lifecycle/config façade** (platform UI, `applet` RPC, uart/rpc console). Builtin lifecycle: `create`/`destroy` for the instance, `start`/`stop` to run it — no `restart` action.

```
┌─────────────────────────────────────────────────────────────┐
│  Cogitor Platform  (MQTT or CoAP)                           │
│  RPC applet / cmd / attributes features+apps+transport      │
└────────────────────────────┬────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────┐
│  Applets (embed_applet + cogitor IotApplet)                 │
│  iot │ mqtt │ coap │ ota │ led │ uart │ rpc                 │
└────────────────────────────┬────────────────────────────────┘
                             │ gates / wraps
┌────────────────────────────▼────────────────────────────────┐
│  Services (ServiceRegistry)                                 │
│  Wifi · MqttService · IotService · Metrics · Ntp · Log · …  │
└────────────────────────────┬────────────────────────────────┘
                             │
┌────────────────────────────▼────────────────────────────────┐
│  embed · FreeRTOS · ESP-IDF · SPIFFS /storage · NVS fctry   │
└─────────────────────────────────────────────────────────────┘
```

| Layer | Lives in | Job |
|-------|----------|-----|
| Infra | `embed`, `embed_core` | EventLoop, Wi‑Fi, NVS, Metrics collection |
| Transport | `MqttService` / `embed_coap` | Bytes on the wire; one session |
| Cloud client | `cogitor_iot` `IotService` | Topics/RPC/attrs/telemetry mapping |
| Feature gates | applet **`iot`** | NTP enable, log upload, metrics enable/period |
| Optional HW | `ota`, `led` | Firmware update, strip |
| Console | `uart`, `rpc` | Same `!` line protocol |

### Component tree

```
main/                     Product wiring (create services, seed creds, bootstrap applets)
components/
  embed/                  Service, Registry, EventLoop, Signal/Slot, StateMachine, crypto
  embed_core/             Wifi, MqttService, MetricsService, NvsStore, device settings
  embed_extra/            Camera, MJPEG, WS2812
  embed_applet/           Runtime, Console, uart + rpc applets, SPIFFS mount
  embed_coap/             CoAP/DTLS-PSK (CONFIG_EMBED_APPLET_COAP)
  cogitor_iot/            Device SDK + IotApplet + transports + portal + OTA
  alicloud_* / thingsboard/
third_party/              libcoap (EXTRA_COMPONENT_DIRS)
```

### Boot sequence

```mermaid
sequenceDiagram
  participant Main as app_main
  participant NVS as NVS/fctry
  participant Reg as ServiceRegistry
  participant RT as applet::Runtime
  participant Wifi as WifiService
  participant Iot as IotService

  Main->>Main: EventLoop.init()
  Main->>NVS: initFlash / factory-reset GPIO (BOOT only)
  alt needsConfigPortal
    Main->>Wifi: SoftAP + ConfigPortal
    Note over Main: UART !RESTORE can recover backup
  else credentials OK
    Main->>Reg: create Wifi, Metrics, Mqtt?, Iot(+transport), Ntp, Log, Ota?, …
    Main->>Reg: startAll()
    Main->>RT: mount SPIFFS, register builtins + IotApplet
    Main->>RT: bootstrap(transportPref)
    RT->>RT: create+start non-transport applets (iot, ota, led, uart, rpc)
    RT->>RT: start preferred transport applet only
    Wifi->>Iot: STA up → connect MQTT or CoAP
    Iot->>Iot: report features/apps/transport; DeviceInfo
  end
```

### Transport switch

Exactly one of `mqtt` / `coap` runs. RPC `applet` action `transport.set` schedules a deferred swap (~400 ms) so the reply can leave on the old session.

```mermaid
sequenceDiagram
  participant P as Platform
  participant Iot as IotService
  participant RT as Runtime
  participant Old as mqtt|coap applet
  participant New as other transport

  P->>Iot: RPC applet transport.set
  Iot->>RT: setTransport(name)
  RT-->>P: 0 scheduled
  Note over RT: ~400 ms worker
  RT->>Old: stop()
  RT->>Iot: switchTransport(name)
  RT->>New: start()
  RT->>P: reported apps + transport
```

### `iot` applet and cloud features

`IotService` always owns the session. Applet **`iot`** only gates optional features (NVS `applets` / `iot_cfg`):

| Key | Type | Default | Effect |
|-----|------|---------|--------|
| `ntpEnabled` | bool | true | NTP on connect + resync |
| `logsEnabled` | bool | true | Upload device logs |
| `logLevel` | enum | `info` | `error`…`verbose` upload floor |
| `metricsEnabled` | bool | true | Collect + publish system metrics |
| `metricsPeriodS` | number | 10 | Period seconds (1…3600) |

`applet` `stop` on `iot` pauses NTP / log upload / metrics; transport and RPC stay up. There is **no** separate `metrics` applet.

```mermaid
sequenceDiagram
  participant P as Platform
  participant RPC as applet RPC
  participant IotA as IotApplet
  participant Ntp as NtpService
  participant Log as LogService
  participant Met as MetricsService
  participant Br as MetricsBridge

  P->>RPC: config-set name=iot
  RPC->>IotA: setConfig(json)
  IotA->>IotA: save NVS iot_cfg
  IotA->>Ntp: setEnabled
  IotA->>Log: setUploadEnabled / setMinLevel
  IotA->>Met: setCollectEnabled / setIntervalMs
  IotA->>Br: setPublishEnabled
  RPC-->>P: 0 ok
```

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
  "features": ["applets", "transport-mqtt", "transport-coap", "uart", "cmd"],
  "transport": { "active": "mqtt", "available": ["mqtt", "coap"] },
  "apps": {
    "iot": "running",
    "mqtt": "running",
    "coap": "stopped",
    "ota": "running",
    "led": "running",
    "uart": "running",
    "rpc": "running"
  }
}
```

### Runtime / messages

1. `EventLoop::init()` → NVS → create services → `startAll()`
2. Mount SPIFFS, register factories, `Runtime::bootstrap(transportPref)`
3. Work on `embed_evt` + FreeRTOS tasks; `app_main` idle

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
