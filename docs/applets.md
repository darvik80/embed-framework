# Applets and core runtime

This document describes the **operator façade** (applets) and the **always-on mechanics** (services / `embed` core) in embed-framework.

Contract for the Cogitor UI and RPC shapes: [iot-platform-embed-applets-spec.md](iot-platform-embed-applets-spec.md).

## Mental model

Services are the durable machinery: Wi‑Fi, MQTT/CoAP sockets, LED RMT, metrics collectors, OTA client. They live in `ServiceRegistry`, start with `startAll()`, and talk over `Signal`/`Slot` on the `embed_evt` loop.

Applets are a thin lifecycle and configuration surface for humans and the cloud UI. They do **not** duplicate the service stack. An applet is a **catalog row** (`CapabilityDef`) plus a backing service that implements the `Capability` interface; `start` / `stop` call `enable()` / `disable()` on that service (or flip console/transport flags). `manifest.properties` drives forms; optional `manifest.ui` declares panels (for example the Lua `editor`). There are no per-applet adapter classes and no factories.

Architecture and wiring use **hand SVG** (`docs/images/*.svg`). Mermaid stays for **sequence** only.

![Layer stack](images/architecture-layers.svg)

![Interaction](images/applet-interaction.svg)

![Applet roles](images/applet-roles.svg)

![Lifecycle](images/applet-lifecycle.svg)

![Autostart](images/applet-autostart.svg)

## Core framework (`components/embed`)

| Primitive | Purpose |
|-----------|---------|
| `Service` / `ServiceRegistry` | Fixed-size placement pool; create in `main`, `startAll()` once |
| `EventLoop` (`embed_evt`) | Framework bus for `Signal`/`Slot` |
| `Signal` / `Slot` | Typed, trivially copyable messages (`sizeof` ≤ `EMBED_MAX_EVENT_DATA_SIZE`) |
| `StateMachine` (CRTP) | Deterministic local FSM |
| `embed::crypto` | SHA-256 / MD5 / HMAC without pinning mbedtls major version |

Rules that keep the device stable:

- Slot handlers stay short; TLS, HTTP, and flash writes run on dedicated tasks.
- Large service state lives on the heap; the registry object stays ≤ `EMBED_SERVICE_SIZE`.
- Secrets live in NVS `fctry`, never as source literals.

Supporting packages: `embed_core` (Wi‑Fi, metrics, device settings), `embed_mqtt` / `embed_coap`, `embed_http_*`, `embed_extra` (camera, MJPEG, WS2812), `cogitor_iot` (session, portal, OTA, device RPC).

## Applet catalog

Compile-time gates live under menuconfig **Embed Applets** / **Cogitor IoT**. Disabled modules do not register catalog rows and must not appear in `reported.features` / `apps`.

| Name | Role | Hard `dependsOn` | Soft `softDepends` | Responsibility |
|------|------|------------------|--------------------|----------------|
| `iot` | Core | — | `mqtt`, `coap` | Gates NTP/logs/metrics/OTA/attrs on `IotService`; always on |
| `mqtt` | Transport | — | — | MQTT session; XOR with `coap` |
| `coap` | Transport | — | — | CoAP/DTLS-PSK session |
| `led` | Normal | — | — | `LedStripService`: WS2812 strips + `led_*` RPC |
| `garland` | Normal | `led` | — | `GarlandService`: on-device effects |
| `lua` | Normal | — | `led`, `iot` | `LuaService`: one script + sandbox bindings |
| `uart` | Normal | — | — | UART console frontend (`!` lines) |
| `rpc` | Normal | — | — | RPC console frontend (`cmd` + `install-*` / `source-*`) |

`list` / `info` expose `dependsOn` and `softDepends` at the **top level** for the platform UI. Hard deps are enforced by `Runtime::start` (the dep must already be running; bootstrap starts applets without deps first); soft deps are informational only.

### Implementation shape

Each row names a backend; `Runtime` reads state and drives start/stop through it:

| `CapabilityDef::backend` | Rows | State source | `start` / `stop` |
|--------------------------|------|--------------|------------------|
| `Backend::Service` | `iot`, `led`, `garland`, `lua` | `Capability::state()` on the service resolved from `ServiceRegistry` | `enable()` / `disable()` |
| `Backend::Console` | `uart`, `rpc` | `ConsoleService` uart/rpc flags | enable/disable the console frontend |
| `Backend::Transport` | `mqtt`, `coap` | `TransportManager::started()` + active name | bootstrap and `transport.set` only |

`Capability` (`embed_applet/capability.hpp`) is implemented by the services themselves: `state()`, `ramBytes()`, `enable()`, `disable()`, `failReason()`, `configJson()`, `setConfig()`. Rows are registered by the owning component through `registerXxxApplets(Runtime&)`; the catalog itself is `CapabilityRegistry` (add/find/iterate, JSON producers). `Runtime` is the only layer that maps rows to backends and NVS policy.

### `iot` (Core)

`IotService` always owns the cloud session. The applet only enables or pauses **compiled** features via NVS/`config-set`:

| Property | Effect when enabled |
|----------|---------------------|
| `ntpEnabled` | NTP sync on connect |
| `logsEnabled` / `logLevel` | Log upload |
| `metricsEnabled` / `metricsPeriodS` | System metrics publish |
| `otaEnabled` | Accept platform OTA |
| `attrsEnabled` | Desired attribute path (reported attrs always) |

`stop` / `destroy` on `iot` return `409`. There is no separate `ota` / `metrics` / `ntp` / `logs` applet.

### `mqtt` / `coap` (Transport)

Exactly one transport runs. Switching uses `applet` `transport.set`: persist preference, reply `scheduled`, reboot so the previous stack tears down cleanly. Boot reads NVS and starts only the chosen transport.

### `led` and `garland`

`LedStripService` **owns** strip attachments. The `led` row's `enable()` registers cloud RPC helpers; `disable()` detaches all strips and unregisters RPC. `refs` in `list` / `info` is computed live as the number of running applets whose `dependsOn` is this row; stopping `led` while any dependent runs returns `409 refs > 0`.

`garland` depends on `led`. It paints effects on-device from config (strips, mode, effect, interval, quiet/active windows). The platform should send configuration, not per-frame pixel RPCs. On stop, garland clears pixels but does not steal strip ownership from `led`.

### `lua`

Single script at `/storage/apps/lua/main.lua` (≤ 16 KiB, IEEE CRC-32 on transfer). Sandbox: no `io` / `os` / `package.loadlib`. Own FreeRTOS task, custom allocator, instruction budget. Script errors mark the applet `failed` with `failReason`; they must not crash the firmware.

Bindings (Lua C API only on the lua task):

| API | Backend |
|-----|---------|
| `gpio.*` | `driver/gpio` |
| `led.*` | `LedStripService` |
| `iot.telemetry` / `attr` / `on_rpc` / `on_desired` | `IotService` |
| `log.*` | ESP log |
| `every(ms, fn)` | `esp_timer` → queue → lua task |

Editor contract: `manifest.ui` panel `type=editor`; Load = `source-get`; Save = `source-begin` / `source-chunk` / `source-end`. Requires running `rpc`. After successful `source-end`, device soft-restarts `lua` if it was running. Platform UI consumes the [spec](iot-platform-embed-applets-spec.md); this repo does not patch `iot-platform-go`.

### `uart` and `rpc`

Shared `embed::applet::Console` line protocol (`!PING`, `!LS`, `!PUT`/`!D`/`!END`, `!APPS`, …).

- **uart** — physical UART (default UART0), including reboot and streaming.
- **rpc** — Cogitor method `cmd` with filtered lines; `install-*` and `source-*` reuse the same transfer machinery. File and script CRCs are **IEEE 802.3** (`esp_rom_crc32_le(0, …)`).

## Bootstrap order

```mermaid
sequenceDiagram
  participant Main
  participant Reg as ServiceRegistry
  participant Rt as applet::Runtime
  participant Iot as IotService
  Main->>Main: EventLoop::init + NVS
  Main->>Reg: create services
  Main->>Reg: startAll()
  Main->>Rt: mountStorage + register catalog rows
  Main->>Rt: bootstrap(transportPref)
  Main->>Iot: registerAppletRpc + registerDeviceRpc
```

Rendered export: [seq-boot.svg](images/seq-boot.svg). Autostart rules: [applet-autostart.svg](images/applet-autostart.svg).

LED and similar HW applets register their rows **after** `startAll()` so services (and their hardware) exist before `bootstrap` resolves them.

`bootstrap` always starts **Core** (`iot`) and the active **Transport**. **Normal** applets follow NVS `autostart` (comma names). Missing key = first boot → start all Normal and persist. `stop` / `start` rewrite that list.

## Reporting

On connect the device publishes reported attributes roughly as:

```json
{
  "features": ["applets", "rpc", "uart", "lua"],
  "transport": { "active": "coap", "available": ["mqtt", "coap"] },
  "apps": { "iot": "enabled", "lua": "enabled", "garland": "disabled" }
}
```

Wire keeps the legacy `enabled` / `disabled` / `failed` vocabulary (shared with STM32 / UI). The platform also accepts the canonical `running` / `stopped` aliases used in the spec examples.

UI and automation should treat `manifest.properties` and `features` as the source of truth for which controls exist in a given image.
