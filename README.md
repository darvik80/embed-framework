# embed-framework

ESP32-S3 firmware framework on **ESP-IDF ≥ 5.5** (C++20, `-fno-exceptions`). It separates **always-on services** from an **applet** operator façade so field devices can be configured and diagnosed over Cogitor IoT without turning the cloud UI into a second firmware stack.

**Current line: 1.2.x** — applets over existing services; dual transport (MQTT / CoAP); SPIFFS console storage; optional Lua one-script applet.

| Document | Contents |
|----------|----------|
| **[Applets & core](docs/applets.md)** | Each applet, roles, bootstrap, bindings |
| **[Developer manual](docs/embed-framework-manual.md)** | Component API walkthrough |
| **[Applets ↔ platform contract](docs/iot-platform-embed-applets-spec.md)** | RPC, manifests, `source-*` / `install-*` |
| **[MQTT protocol](docs/iot-platform-mqtt-spec.md)** | Short topics v1 |
| **[Architecture notes](docs/architecture.md)** | Events, ownership, NVS |

---

## Design goals

| Goal | Mechanism |
|------|-----------|
| Deterministic structure | Fixed-size `ServiceRegistry`, `Signal`/`Slot` on `embed_evt`, CRTP state machines |
| One cloud session | Cogitor `IotService`; optional Alibaba / ThingsBoard providers |
| Constrained links / NAT | MQTT **or** CoAP/DTLS-PSK — one active transport, switch via RPC + reboot |
| Field ops without full OTA | uart/rpc console + applet `config-set` + chunked SPIFFS transfer |
| Secrets across OTA | NVS `fctry`, SoftAP portal; Secure Boot and flash-encryption friendly images |

Applets are **not** a parallel application model. Services remain the mechanics; applets expose lifecycle, manifests, and config to operators and the platform UI.

![Runtime layers](docs/images/architecture-layers.svg)

```mermaid
flowchart LR
  subgraph ops [Operators]
    P[Cogitor UI]
    U[UART console]
  end
  subgraph device [Device]
    A[Applets]
    S[Services]
    E[embed + IDF]
  end
  P -->|RPC applet/cmd| A
  U -->|! lines| A
  A -->|enable / config| S
  S --> E
```

---

## Component map

```
main/                 Product wiring only
components/
  embed/              Service, Registry, EventLoop, Signal/Slot, crypto
  embed_core/         Wi‑Fi, Metrics, NVS helpers, device settings
  embed_mqtt/         MqttService
  embed_coap/         CoAP/DTLS-PSK client
  embed_http_*/       OTA GET + portal/MJPEG HTTP
  embed_extra/        Camera, MJPEG, WS2812, led + garland applets
  embed_applet/       Runtime, Console, uart + rpc
  embed_lua/          Builtin lua applet + bindings
  cogitor_iot/        Session, portal, OTA, IotApplet, device RPC
  alicloud_* / thingsboard/
third_party/          libcoap, Lua 5.4 (EXTRA_COMPONENT_DIRS)
```

---

## Applets (summary)

Full detail: **[docs/applets.md](docs/applets.md)**. Roles:

![Applet roles](docs/images/applet-roles.svg)

| Applet | Role | What it does |
|--------|------|----------------|
| `iot` | Core | Gates NTP / logs / metrics / OTA / desired attrs; cannot be destroyed |
| `mqtt` / `coap` | Transport | Wire session; exclusive; `transport.set` → reboot |
| `led` | Normal | Owns WS2812 strips and `led_*` RPC while running |
| `garland` | Normal | On-device effects; `dependsOn: led` |
| `lua` | Normal | One script `/storage/apps/lua/main.lua`; `source-*` editor contract |
| `uart` / `rpc` | Normal | Shared `!` console (UART vs Cogitor `cmd`) |

```mermaid
stateDiagram-v2
  [*] --> Stopped
  Stopped --> Running: start
  Running --> Stopped: stop
  Running --> Failed: hard error
  Failed --> Stopped: stop
  note right of Running
    Core iot: stop pauses gates only
    Transport: use transport.set
  end note
```

**Lua (v1):** IEEE CRC-32 chunk transfer; sandbox without `io`/`os`/`package`; bindings `gpio`, `led`, `iot`, `log`, `every`. Platform editor UI is specified in the applets contract — this repository does not modify `iot-platform-go`.

**Reporting** on connect (shape):

```json
{
  "features": ["applets", "rpc", "uart", "lua"],
  "transport": { "active": "mqtt", "available": ["mqtt", "coap"] },
  "apps": { "iot": "enabled", "led": "enabled", "lua": "enabled" }
}
```

---

## Boot and transport switch

```mermaid
sequenceDiagram
  participant M as main
  participant R as ServiceRegistry
  participant A as applet::Runtime
  M->>M: EventLoop + NVS fctry
  M->>R: create services
  M->>R: startAll()
  M->>A: mount SPIFFS, register factories
  M->>A: bootstrap(transportPref)
  M->>M: registerAppletRpc / registerDeviceRpc
```

Transport switch: `applet` `transport.set` persists NVS, answers `scheduled`, reboots (~400 ms). Boot starts only the stored transport.

![Boot sequence](docs/images/seq-boot.svg)

![Transport switch](docs/images/seq-transport-switch.svg)

---

## Quick start

```bash
idf.py set-target esp32s3
idf.py menuconfig    # Embed Framework · Embed Applets · Cogitor IoT
idf.py build flash monitor
```

Secure Boot + flash encryption builds require a signed app image and encrypted write (`--encrypt`) for the app (and partition table when applicable). Intentional factory reset: hold **BOOT** (~3 s). SoftAP portal recovery while the PC stays on LAN Wi‑Fi: UART `!RESTORE`.

Menuconfig gates: `CONFIG_EMBED_APPLET_{MQTT,COAP,UART,RPC,LUA,…}` and `COGITOR_IOT_*` feature bits. `sdkconfig.defaults` assumes **octal** PSRAM (N8R8) with `CONFIG_SPIRAM_IGNORE_NOTFOUND`. Keep secrets in local `sdkconfig` / NVS — not in git.

### Partitions (`partitions_ota.csv`, 16 MB)

| Partition | Role |
|-----------|------|
| `ota_0` / `ota_1` | Dual app slots |
| `storage` | SPIFFS `/storage` (not flash-encrypted) |
| `fctry` | Credentials NVS |
| `nvs_key` | NVS encryption keys |

### Config portal

| Trigger | Effect |
|---------|--------|
| Hold **BOOT** ~3 s | Wipe `fctry`, SoftAP |
| RPC `factory_reset` / `config_portal` | Wipe+AP / AP without wipe |
| SoftAP **Restore backup** / UART `!RESTORE` | Restore backup, clear portal flag |
| Web Save / `import_credentials` | Write `fctry`, reboot STA |

---

## Tests

```bash
cmake -S host_test -B host_test/build
cmake --build host_test/build
ctest --test-dir host_test/build --output-on-failure
```

See [host_test/README.md](host_test/README.md), [docs/testing.md](docs/testing.md), [docs/ci.md](docs/ci.md).

Agent skills (Cursor): `.cursor/skills/embed-framework`, `embed-new-service`, `embed-new-component`.
