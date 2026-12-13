# ТЗ для Cogitor IoT Platform: встроенные апплеты, консоль и CoAP

Версия: v3.5 · Прошивка: `embed-framework` (ESP32-S3, ESP-IDF 5.5)

Документ определяет контракт между прошивкой `embed-framework` и Cogitor IoT Platform. Builtin-апплеты встроены в образ; `Kind::External` зарезервирован (update stub). SPIFFS — данные и **один** пользовательский Lua-скрипт (`/storage/apps/lua/main.lua`).

**v3.5.** На устройстве апплет — строка каталога (`CapabilityDef`) с бэкендом-сервисом (`Capability`); adapter-классов и фабрик нет. Wire-контракт не менялся. `refs` вычисляется из запущенных зависимых; `start` требует уже запущенный hard-dep. Примеры используют canonical `running`/`stopped`, прошивка шлёт legacy-aliases.

**v3.4.** Единая вкладка Applets (List / Console / Install / Details). Для builtin `lua` (если `features` содержит `lua`): панель **editor** в Details + RPC `source-*` (один скрипт, без multi-app install-by-URL).

---

## 1. Цель и границы

Платформа должна:

* обнаруживать поддержку апплетов и транспортов через reported-атрибуты;
* показывать **единую** вкладку Applets (List / Console / Install) для любого устройства с `features: applets`;
* показывать builtin-апплеты `iot`, `led`, `garland`, `lua` (если в образе), `mqtt`, `coap`, `uart`, `rpc` (и остальные из `list`);
* включать/выключать обычные апплеты через RPC `applet` (`start`/`stop`/`restart`);
* переключать единственный активный IoT-транспорт между MQTT и CoAP;
* предоставлять операторскую консоль через UART и фильтрованный RPC `cmd` (подвкладка Console);
* передавать файлы чанками в SPIFFS через `applet/install-*` (кнопка Install / Update);
* для `lua`: редактор исходника в Details (`manifest.ui` panel `editor`) и RPC `source-*`;
* поддерживать CoAP binding: DTLS-PSK, POST uplink и Observe downlink.

В эту спецификацию не входят:

* полноценная установка/обновление external-апплетов (RPC `update` → `501`);
* установка скриптов/апплетов по URL;
* проверка цифровой подписи загружаемых файлов;
* Wasm / Python / несколько независимых script-апплетов (v1 = **один** файл `main.lua`).

Действия `install-*` сохраняют произвольный файл в SPIFFS. Действия `source-*` пишут только скрипт апплета `lua`.

---

## 2. Модель апплетов

### 2.1. Role

| Role | Wire | Поведение |
|---|---|---|
| `normal` | Normal | `start`/`stop` (enable/disable) |
| `transport` | Transport | ≥1 активен; переключение только `transport.set` |
| `core` | Core | нельзя `stop`/`destroy` (`409 always on`) |

### 2.2. Kind

| Kind | Действия |
|---|---|
| `builtin` | только enable/disable (`start`/`stop`); `create`/`destroy`/`update` запрещены |
| `external` | enable/disable + `update` (пока `501 not implemented`) |

### 2.3. Доступные апплеты

| Имя | Role | Kind | Назначение |
|---|---|---|---|
| `iot` | core | builtin | Cloud features NTP/logs/metrics/OTA — compile-time + `config-get`/`config-set`; softDepends=`mqtt`,`coap` |
| `led` | normal | builtin | WS2812: `LedStripService` (strips + RPC `led_attach`/`set_led`/…) |
| `garland` | normal | builtin | `GarlandService`: эффекты гирлянды (**dependsOn**=`led`); конфиг как plugin `led-garland` |
| `lua` | normal | builtin | `LuaService`: один скрипт (`main.lua`); softDepends=`led`,`iot`; editor + `source-*` |
| `mqtt` | transport | builtin | IoT-транспорт MQTT |
| `coap` | transport | builtin | IoT-транспорт CoAP |
| `uart` | normal | builtin | Консоль UART |
| `rpc` | normal | builtin | Консоль через RPC `cmd` / `install-*` |

Отдельных апплетов `ota` / `metrics` / `ntp` / `logs` нет — всё внутри `iot`. Состав образа задаёт menuconfig. `lua` появляется в `list` / `reported.apps` только если собран (`features` содержит `"lua"`).

#### Зависимости (`dependsOn` / `softDepends`)

| Поле | Смысл | Runtime |
|------|--------|---------|
| `dependsOn` | string, один hard-dep | `start` требует, чтобы dep уже был запущен (иначе `409 dependency not running`); `stop` dep при `refs>0` → `409` |
| `softDepends` | string[], подсказка UI | **не** enforce при `start`; отсутствие сервиса = ошибка вызова / degraded |

- `iot` **не** имеет hard `dependsOn` на transport: активен ровно один из `mqtt`/`coap` (`transport.set`). В `softDepends` оба имени — для UI.
- `lua` не блокирует старт без `led`/`iot`; bindings падают в Lua error, если сервис отсутствует.
- Поля отдаются в **`list` и `info` (top-level)**; дублируются в `manifest` при наличии.

### 2.4. Жизненный цикл

После bootstrap каждая зарегистрированная строка каталога разрешается в свой бэкенд (сервис создан в `main` до `bootstrap`). Состояния на проводе (общий словарь с STM32 / UI):

| Wire | Смысл | Устаревший alias |
|---|---|---|
| `running` | запущен | `enabled` |
| `stopped` | остановлен | `disabled` |
| `failed` | ошибка старта | — |
| `missing` | экземпляр отсутствует (external / будущие сценарии) | — |

Платформа принимает оба словаря (`enabled`→`running`, `disabled`→`stopped`). Текущая прошивка `embed-framework` отдаёт legacy-словарь `enabled`/`disabled`/`failed` в `list`, `status`, `info` и `reported.apps`, чтобы не менять wire при обновлении прошивки; примеры в этом документе используют canonical `running`/`stopped`. Новый код вправе слать canonical-форму — платформа обязана принимать обе.

`start` / `stop` / `restart` = lifecycle. Для builtin `create`/`destroy` → `400 builtin always present`. Автозапуск: Core всегда; Normal только из NVS `autostart` (первый boot — все Normal + persist). Desired `apps` не применяется.

Транспорты самоисключающие: активен только `mqtt` или `coap` (`transport.set` + reboot).

### 2.5. Реализация на устройстве (не часть wire-контракта)

Апплет — строка `CapabilityDef` (имя, role, версия, deps, manifest builder, RAM hint, backend) в `CapabilityRegistry`. Состояние и RAM читаются из бэкенда:

| Backend | Апплеты | Источник состояния | start/stop |
|---|---|---|---|
| `Service` | `iot`, `led`, `garland`, `lua` | `Capability::state()` сервиса из `ServiceRegistry` | `enable()` / `disable()` |
| `Console` | `uart`, `rpc` | флаги `ConsoleService` | включить/выключить фронтенд |
| `Transport` | `mqtt`, `coap` | `TransportManager::started()` + активное имя | только bootstrap / `transport.set` |

Per-applet adapter-классов и фабрик нет; `registerXxxApplets(Runtime&)` лишь добавляет строки. `refs` и JSON-представления вычисляются из каталога на лету.

---

## 3. Обнаружение поддержки

```json
{
  "features": ["applets", "rpc", "uart"],
  "transport": {
    "active": "coap",
    "available": ["mqtt", "coap"]
  },
  "apps": {
    "iot": "running",
    "coap": "running",
    "mqtt": "stopped",
    "led": "running",
    "uart": "running",
    "rpc": "running"
  }
}
```

Платформа определяет семейство embed по наличию объекта `transport` (без него — STM32). UI при этом **не** ветвится: Console и Install доступны в обоих случаях.

### 3.1. Features

| Feature | Значение |
|---|---|
| `applets` | RPC `applet` и вкладка Applets (List + Console + Install) |
| `rpc` | Апплет `rpc` и метод `cmd` (без `rpc` Console на платформе недоступна по RPC) |
| `uart` | UART-консоль на устройстве |

Транспорты **не** дублируются в `features` — только в `transport.available`.

### 3.2. Apps и transport

* `reported.apps` — состояния всех экземпляров (`running`/`stopped`/`failed`).
* `reported.apps` — отчёт; платформа не пишет `desired.apps`.
* `reported.transport.active` / `available` — активный и собранные транспорты; при наличии `available` UI показывает переключатель транспорта.

---

## 4. Транспорт CoAP (binding)

### 4.1. Подключение

| Параметр | Значение |
|---|---|
| Endpoint | `coaps://<host>:5684` (UDP) |
| Протокол | DTLS 1.2, **PSK** (pre-shared key) |
| PSK identity | `{product_id}.{device_id}` (то же, что `client_id` в MQTT) |
| PSK key | 32-байтный секрет из поля `dtls.psk` ответа платформы (hex). Это **не** строка access token (MQTT password). Выдаётся при создании и перевыпуске устройства. |
| Content-Format | `50` (`application/json`) |

Правила:

* Платформа обязана отклонить DTLS-сессию с неизвестным identity.
* PSK — 32 байта случайных данных. Платформа отдаёт его в `dtls.psk` вместе с `identity` и `uri` (`coaps://<host>:5684`).
* Ротация (`rotate_device_token`) меняет и токен MQTT, и PSK. Старая DTLS-сессия отклоняется. Устройство переподключается с новыми данными.
* Платформа отдаёт `dtls` в ответе `create_device`: endpoint `coaps://iot-mqtt.cogitor.dev:5684`, identity `{product}.{device}`.

### 4.2. Uplink: POST

Путь ресурса совпадает с короткой формой MQTT-топика (`v1/t` соответствует `/v1/t`). Тело — JSON того же формата, что и в MQTT (`id`, `code`, `message`, `data` и другие поля конкретного сообщения).

| Назначение | CoAP | Эквивалент MQTT |
|---|---|---|
| Heartbeat / presence | `POST /v1/s` | `v1/s` (LWT), см. §4.4 |
| Telemetry | `POST /v1/t` | `v1/t` |
| Events | `POST /v1/e` | `v1/e` |
| Attr report | `POST /v1/a` | `v1/a` |
| Attr request | `POST /v1/a/req` | `v1/a/req` |
| RPC response | `POST /v1/r/res` | `v1/r/res` |
| Client RPC request | `POST /v1/r/creq` | `v1/r/creq` |
| NTP request | `POST /v1/n/req` | `v1/n/req` |
| OTA version | `POST /v1/o/ver` | `v1/o/ver` |
| OTA query | `POST /v1/o/q` | `v1/o/q` |
| OTA progress | `POST /v1/o/p` | `v1/o/p` |
| Logs | `POST /v1/l` | `v1/l` |

Все uplink-сообщения используют тип `CON`. Ответ `2.04 Changed` означает приём. При `5.xx` устройство повторяет запрос с backoff.

### 4.3. Downlink: Observe

Downlink использует Observe (RFC 7641). Устройство подписывается GET-запросом с `Observe: 0`:

| Ресурс | Эквивалент MQTT |
|---|---|
| `/v1/a/upd` | `v1/me/a/upd` (desired) |
| `/v1/r/cmd` | `v1/me/r/req` (RPC), **не** `/v1/r/req` |
| `/v1/o/upd` | `v1/me/o/upd` (OTA update/cancel) |

Платформа регистрирует Observe только на этих трёх ресурсах. Пути `a/res`, `r/req`, `r/cres`, `n/res`, `o/can` из ранних черновиков CoAP-сервер не обслуживает.

Правила:

* После reboot и после смены транспорта устройство переподписывается.
* Платформа не хранит Observe-состояние дольше DTLS-сессии.
* Notification содержит JSON того же формата, что и MQTT payload.
* Политика очереди нотификаций для offline-устройства определяется платформой.

### 4.4. Presence без LWT

В CoAP нет Last Will. Presence строится на heartbeat:

* устройство отправляет `POST /v1/s` с `{"id":"<n>","online":true,"ts":<ms>}` каждые **60 с** по умолчанию; допустимый конфигурируемый диапазон — 30–300 с;
* между heartbeat устройство отправляет CoAP ping — пустое CON-сообщение — для поддержки NAT-сессии;
* платформа помечает устройство offline после трёх пропущенных heartbeat подряд, по умолчанию примерно через 180 с.

Для CoAP переход в offline занимает до трёх минут. Для MQTT он почти мгновенный благодаря LWT. UI должен объяснять эту разницу.

### 4.5. RPC-семантика

* Конверт запроса идентичен MQTT: `{ "id", "method", "params" }`.
* Конверт ответа: `{ "id", "code", "message", "data" }`.
* Таймаут платформы — 30 с; при отсутствии ответа используется `408`.
* Коды прикладных ошибок приведены в §8.
* Блочная передача RFC 7959 обязательна для payload больше 1 КБ. Платформа использует Block1/Block2, устройство принимает Block1 для downlink.

### 4.6. Один активный транспорт

* Одновременно работает одна IoT-сессия: MQTT или CoAP.
* Переключение выполняется RPC `applet` с `action: "transport.set"`.
* Устройство отвечает `scheduled`, примерно через 400 мс сохраняет выбор в NVS и перезагружается; после boot открывается только выбранный транспорт.
* Во время переключения устройство может быть offline до 30 с.
* После успешного переключения обновляются `reported.transport.active` и состояния транспортных апплетов.
* Если одновременно появились две сессии устройства, платформа закрывает старую и принимает новую.

---

## 5. RPC `applet`

Все операции используют `method: "applet"` и `params.action`.

### 5.1. `list`

Запрос:

```json
{ "id": "1", "method": "applet", "params": { "action": "list" } }
```

Ответ `data`:

```json
{
  "applets": [
    { "name": "coap", "kind": "builtin", "role": "transport", "state": "running", "ram": 16384, "refs": 0, "version": "1.0.0" },
    { "name": "mqtt", "kind": "builtin", "role": "transport", "state": "stopped", "ram": 0, "refs": 0, "version": "1.0.0" },
    { "name": "led", "kind": "builtin", "role": "normal", "state": "running", "ram": 1024, "refs": 1, "version": "1.0.0" },
    { "name": "garland", "kind": "builtin", "role": "normal", "state": "running", "ram": 4096, "refs": 0, "version": "1.0.1", "dependsOn": "led" },
    { "name": "iot", "kind": "builtin", "role": "core", "state": "running", "ram": 3072, "refs": 0, "version": "1.0.0", "softDepends": ["mqtt", "coap"] },
    { "name": "lua", "kind": "builtin", "role": "normal", "state": "running", "ram": 16384, "refs": 0, "version": "1.0.0", "softDepends": ["led", "iot"] }
  ]
}
```

| Поле | Тип | Описание |
|---|---|---|
| `name` | string | `[a-z0-9_-]{1,15}` |
| `kind` | string | `builtin` или `external` |
| `role` | string | `normal`, `transport`, `core` |
| `state` | enum | `running`, `stopped`, `failed` (`enabled`/`disabled` — deprecated aliases) |
| `ram` | number | Оценка памяти; `0` если `stopped` |
| `refs` | number | Число запущенных апплетов, у которых этот указан в hard `dependsOn` (вычисляется на лету) |
| `version` | string | Версия |
| `dependsOn` | string? | Hard-dep (опускается, если нет) |
| `softDepends` | string[]? | Подсказка UI (опускается, если нет) |

UI **должен** показывать `dependsOn` / `softDepends` в List и Details (например chip «needs led»).

### 5.2. `status`

```json
{ "id": "2", "method": "applet", "params": { "action": "status" } }
```

```json
{
  "apps": {
    "iot": "running",
    "led": "stopped",
    "mqtt": "stopped",
    "coap": "running",
    "uart": "running",
    "rpc": "running"
  }
}
```

### 5.3. `info`

```json
{ "id": "3", "method": "applet", "params": { "action": "info", "name": "rpc" } }
```

```json
{
  "name": "garland",
  "kind": "builtin",
  "role": "normal",
  "state": "running",
  "ram": 4096,
  "refs": 0,
  "version": "1.0.1",
  "dependsOn": "led",
  "manifest": {
    "kind": "builtin",
    "abi": 2,
    "title": "LED garland",
    "dependsOn": "led",
    "properties": []
  },
  "config": {}
}
```

Top-level `dependsOn` / `softDepends` совпадают с методами апплета (и обычно с полями `manifest`). При поддержке конфигурации ответ содержит `config`. Неизвестный `name` → `404 not installed`.

Полный контракт `manifest.ui` — §5.8. Console — общая подвкладка через RPC `cmd`. Details: identity + deps + `properties` + при наличии panel `editor` — редактор скрипта (`source-*`, §5.10).

### 5.4. `create` и `destroy`

Для **builtin** всегда `400 builtin always present` (строка каталога присутствует в образе).

Для **external** (когда появится): `create`/`destroy` управляют экземпляром; stub пока через `update` → `501`.

### 5.5. `start`, `stop`, `restart`, `update`

```json
{ "id": "6", "method": "applet", "params": { "action": "start", "name": "led" } }
{ "id": "7", "method": "applet", "params": { "action": "stop", "name": "led" } }
{ "id": "7b", "method": "applet", "params": { "action": "restart", "name": "led" } }
{ "id": "8", "method": "applet", "params": { "action": "update", "name": "led" } }
```

* `start` / `stop` / `restart` — lifecycle; Normal попадает в NVS autostart.
* `mqtt`/`coap`: `409 use transport.set` (в UI — только Switch transport).
* `iot` (Core): `stop`/`restart` → `409 always on`; NTP/logs/metrics/OTA через `config-set`.
* `update` на builtin → `400 update not supported`; на external → `501 not implemented`. Установка файла с платформы — через `install-*`, не через `update`.
* `refs > 0` → `409 refs > 0`.
* Остановка `rpc` отключает `cmd` и `install-*` до нового `start`.

### 5.6. `transport.set`

```json
{
  "id": "9",
  "method": "applet",
  "params": { "action": "transport.set", "transport": "mqtt" }
}
```

Успешный ответ:

```json
{ "id": "9", "code": 0, "message": "scheduled" }
```

Устройство отвечает `scheduled`, roughly через 400 мс сохраняет выбор в NVS и **перезагружается**, чтобы полностью выгрузить прежний транспорт (MQTT/CoAP/libcoap). После boot поднимается только выбранный транспорт. Если выбран уже активный — `0 ok` без reboot. Недоступный в сборке транспорт возвращает `404`.

### 5.7. `config-get` и `config-set`

```json
{ "id": "10", "method": "applet", "params": { "action": "config-get", "name": "iot" } }
```

Ответ `data` — объект конфигурации или `{}`, если сохранённой конфигурации нет.

```json
{
  "id": "11",
  "method": "applet",
  "params": {
    "action": "config-set",
    "name": "iot",
    "config": { "metricsEnabled": true, "metricsPeriodS": 60 }
  }
}
```

* Возможность записи и допустимые поля определяет конкретный builtin-апплет.
* Неподдерживаемое поле возвращает `400 unknown property`.
* Неверное значение возвращает `400 bad value`.
* Ошибка сохранения возвращает `500 config write failed`.
* Платформа не должна показывать форму конфигурации, если `info.manifest.properties` отсутствует или пуст.
* **Источник правды для формы** — `info.manifest.properties` (только скомпилированные фичи). Не хардкодить полный набор ключей на платформе.

#### Схема `manifest.properties[]`

Каждый элемент — описание поля формы (подмножество plugin `FormField`). Неизвестный `type` — **скрыть** поле (не рендерить `String(object)`).

| `type` | Значение в config | Доп. ключи |
|---|---|---|
| `boolean` | bool | `label`, `default` |
| `number` | number | `min`, `max`, `default`, `label` |
| `string` | string | `label`, `default`, `placeholder` |
| `enum` | string | `values[]`, `default`, `label` |
| `time` | `"HH:MM"` | `label`, `default` |
| `timezone` | IANA string или `""` (local) | `label`, `placeholder` |
| `object` | object | `fields[]` — вложенные properties (рекурсия) |
| `array` | array of objects | `fields[]` — форма элемента; `add` — default item; `add_label` / `remove_label`; `max` — лимит длины |

Пример (фрагмент `garland`):

```json
{
  "key": "strips",
  "type": "array",
  "label": "Strips",
  "max": 4,
  "add": { "gpio": 16, "length": 8 },
  "add_label": "Add strip",
  "remove_label": "Delete strip",
  "fields": [
    { "key": "gpio", "type": "number", "label": "GPIO", "min": 0 },
    { "key": "length", "type": "number", "label": "LEDs", "min": 1, "max": 256 }
  ]
}
```

#### Compile-time фичи `iot` (menuconfig → Cogitor IoT → iot applet features)

| Kconfig | Макрос (`iot_features.hpp`) | Runtime-ключи в config / properties |
|---|---|---|
| `COGITOR_IOT_NTP` | `COGITOR_IOT_HAS_NTP` | `ntpEnabled` |
| `COGITOR_IOT_LOGS` | `COGITOR_IOT_HAS_LOGS` | `logsEnabled`, `logLevel` |
| `COGITOR_IOT_METRICS` | `COGITOR_IOT_HAS_METRICS` | `metricsEnabled`, `metricsPeriodS` |
| `COGITOR_IOT_OTA` | `COGITOR_IOT_HAS_OTA` | `otaEnabled` |
| `COGITOR_IOT_ATTRS` | `COGITOR_IOT_HAS_ATTRS` | `attrsEnabled` |

* Выключенная в образе фича: сервис не собирается; ключ **не** попадает в `manifest.properties` / `config-get`; `config-set` с этим ключом → `400 unknown property`.
* Включённая: сервис есть; рантайм-гейт через `*Enabled` (и уровень/период).

Конфиг апплета `iot` (пример при полном наборе в образе):

```json
{
  "ntpEnabled": true,
  "logsEnabled": true,
  "logLevel": "info",
  "metricsEnabled": true,
  "metricsPeriodS": 10,
  "otaEnabled": true,
  "attrsEnabled": true
}
```

| Ключ | Тип | Смысл | Нужен в образе |
|---|---|---|---|
| `ntpEnabled` | boolean | NTP при connect + resync | `IOT_NTP` |
| `logsEnabled` | boolean | Upload логов (UART не отключается) | `IOT_LOGS` |
| `logLevel` | enum | `error` \| `warn` \| `info` \| `debug` \| `verbose` | `IOT_LOGS` |
| `metricsEnabled` | boolean | Сбор + publish метрик | `IOT_METRICS` |
| `metricsPeriodS` | number | Период метрик, с (1…3600) | `IOT_METRICS` |
| `otaEnabled` | boolean | Принимать OTA с платформы | `IOT_OTA` |
| `attrsEnabled` | boolean | Desired: request + updates с платформы (reported всегда) | `IOT_ATTRS` |

### 5.8. `manifest.ui` (abi ≥ 2)

Девайс **не рисует UI** — объявляет панели и бинды. Платформа **следует** `manifest.ui` (layout + panels). Неизвестный `type` / layout — скрыть панель или fallback на read-only info, не ломать окно.

Если `ui` отсутствует: только identity + форма из `properties` (как abi 1). Опциональный `capabilities[]` — подсказка для дефолтного шаблона, если `ui` нет.

#### Layout

| Значение | Смысл |
|---|---|
| `stack` | панели сверху вниз |
| `split-v` | верх / низ |
| `split-h` | лево / право |
| `tabs` | вкладки по `title` |

Вложенность layout ≤ 2 уровней (`panels[].layout` + вложенные `panels`).

#### Типы панелей (закрытый словарь v1)

| `type` | Рендер | Бинд |
|---|---|---|
| `form` | форма; если нет — брать корневые `properties` | — |
| `console` | ввод строки + ответ | `bind.invoke`: `method`, `in`, `out` |
| `history` | лента req/reply | `bind.follow`: `id` другой панели; **только клиент**, без серверного лога |
| `actions` | кнопки | `items[]`: `label` + `invoke` |
| `status` | read-only поля | `bind.fields` или snapshot `info` |
| `logs` | поток логов | фильтр `module` (опционально) |
| `editor` | текст/код (Lua) | `bind`: get/set через `applet` `source-get` / `source-begin|chunk|end`; `lang` (напр. `"lua"`) |

#### Invoke

Единый контракт вызова:

```json
{ "method": "cmd", "in": "line", "out": "text" }
```

или через applet RPC:

```json
{ "method": "applet", "params": { "action": "…", "name": "…" } }
```

`history` не ходит на устройство — UI копирует пары с панели `follow`.

#### Пример `iot` (только form)

У `iot` обычно нет `ui`: платформа строит форму из `properties`. Явно:

```json
{
  "kind": "builtin",
  "abi": 2,
  "title": "Cogitor IoT Client",
  "properties": [ "…" ],
  "ui": { "layout": "stack", "panels": [ { "id": "cfg", "type": "form", "title": "Config" } ] }
}
```

Отдельных апплетов `metrics` / `ota` нет — часть `iot`. `iot` нельзя stop; гейты только через `config-set`.

### 5.9. Передача файла: `install-*`

Этот контракт передаёт файл в SPIFFS `/storage`. Он не устанавливает исполняемый апплет, не проверяет формат исполняемого кода или цифровую подпись и не меняет автозапуск. Кнопка **Install / Update** на вкладке Applets использует тот же поток и для embed, и для STM32.

```json
{
  "id": "12",
  "method": "applet",
  "params": {
    "action": "install-begin",
    "name": "profile",
    "path": "apps/profile.bin",
    "size": 4305,
    "crc32": "77702bc2"
  }
}
```

Альтернативная форма (модалка платформы, общий контракт со STM32):

```json
{
  "id": "12",
  "method": "applet",
  "params": {
    "action": "install-begin",
    "name": "profile",
    "file": "app",
    "size": 4305,
    "crc32": "77702bc2"
  }
}
```

| Поле | Правило |
|---|---|
| `path` | относительно `/storage`; если задан — используется как есть |
| `file` | `app` → `apps/<name>.app`; `json` → `apps/<name>.json` |
| оба отсутствуют | `apps/<name>.bin` |
| оба заданы | `400` — указать одно |

`name`: `^[a-z0-9_-]{1,15}$`, не `iot`. Размер файла ≤ 65536 байт.

```json
{
  "id": "13",
  "method": "applet",
  "params": {
    "action": "install-chunk",
    "seq": 0,
    "crc32": "5e6f7a8b",
    "data": "<base64>"
  }
}
```

```json
{ "id": "14", "method": "applet", "params": { "action": "install-end" } }
{ "id": "15", "method": "applet", "params": { "action": "install-abort" } }
```

Правила:

* требуется запущенный апплет `rpc`, иначе `503 rpc applet is not running`;
* одновременно поддерживается одна передача;
* новый `install-begin` прерывает незавершённую передачу;
* чанк содержит не более 192 байт до base64-кодирования;
* `seq` начинается с `0` и увеличивается на единицу;
* `crc32` чанка считается по декодированным байтам (IEEE 802.3);
* CRC-32 всего файла задаётся в `install-begin` (8 hex);
* `install-end` проверяет итоговые размер и CRC-32;
* `install-abort` закрывает передачу и удаляет незавершённый файл;
* ответ каждого шага содержит `data.text` (и опционально deprecated `data.reply` с тем же значением).

Примеры `data.text`:

```text
!OK READY
!OK 0
!OK STORED 4305
!OK ABORTED
```

Передача напрямую пишет целевой файл SPIFFS. Платформа не должна считать операцию атомарной заменой существующего файла. Для скрипта `lua` использовать `source-*` (§5.10), не произвольный `install-*`.

### 5.10. Скрипт `lua`: `source-*` и editor

Builtin `lua` (если в образе): **один** файл `/storage/apps/lua/main.lua`. Лимит v1: **16 KiB**.

Доступно при наличии экземпляра `lua` (running или stopped). Требуется запущенный `rpc` (как у `install-*`), иначе `503`.

#### Put (чанки, зеркало install)

| action | params |
|---|---|
| `source-begin` | `name`=`lua`, `size`, `crc32` (hex) |
| `source-chunk` | `seq`, `crc32`, `data` (base64, ≤192 B raw) |
| `source-end` | — |
| `source-abort` | — |

После успешного `source-end` устройство **перезапускает** апплет `lua` (soft restart), если он был `running`.

#### Get

```json
{ "action": "source-get", "name": "lua" }
```

Успех (`size` ≤ 12 KiB):

```json
{ "code": 0, "data": { "text": "-- script…", "size": 1234, "crc32": "a1b2c3d4" } }
```

Если файл больше 12 KiB → `413 too large` (v1 cap 16 KiB на put; get одноразовый до 12 KiB покрывает типичные скрипты). Пустой/отсутствующий файл → `text=""`, `size=0`.

#### Details UI

Если `info.manifest.ui` содержит panel `type=editor` (или `lang=lua` в manifest): показать редактор; Load=`source-get`, Save=`source-begin|chunk|end`. Неизвестный panel type — скрыть, не ломать Details.

Пример фрагмента manifest:

```json
{
  "kind": "builtin",
  "abi": 2,
  "lang": "lua",
  "title": "Lua script",
  "ui": {
    "layout": "stack",
    "panels": [
      { "id": "src", "type": "editor", "title": "main.lua",
        "bind": { "lang": "lua", "get": "source-get", "put": "source-set" } }
    ]
  }
}
```

(`put` = последовательность begin/chunk/end.)

### 5.11. Lua bindings ABI (v1)

Скрипт выполняется в отдельной FreeRTOS-задаче. Блокирующий `sleep` запрещён. Стандартные `io` / `os.execute` / `package.loadlib` недоступны. Ошибка скрипта → applet `failed` + `failReason`, прошивка жива.

```lua
gpio.mode(pin, "in"|"out")
gpio.write(pin, 0|1)
gpio.read(pin) --> 0|1

led.attach(gpio, count, brightness?)  -- нужен LedStripService (applet led)
led.detach(gpio)
led.fill(gpio, r, g, b)
led.set(gpio, offset, length, r, g, b)

iot.telemetry({ key = number|bool|string, ... })
iot.attr({ key = ..., ... })
iot.on_rpc(method, function(params) --> result_table_or_nil end)
iot.on_desired(function(attrs) end)

log.info(msg) / log.warn(msg) / log.error(msg)
every(ms, function() end)   -- esp_timer → очередь задачи lua
```

`reported.features` включает `"lua"`, когда апплет собран.

---

## 6. Общий консольный протокол `uart` и `rpc`

Апплеты `uart` и `rpc` используют один парсер строк. UART принимает строки с обязательным начальным `!`. В RPC `cmd` начальный `!` необязателен. Командное слово регистронезависимо.

Максимальная длина строки — 317 байт полезного текста. Максимальный ответ — 511 байт.

### 6.1. Команды

| Команда | Назначение | Типичный ответ |
|---|---|---|
| `!PING` | Проверка доступности консоли | `!OK PONG` |
| `!LS flash [dir]` | Список каталога SPIFFS `/storage` | `!OK name:size,dir/` |
| `!PUT flash <path> <size> <crc32>` | Начало записи файла | `!OK READY` |
| `!D <seq> <crc32> <base64>` | Передача чанка до 192 байт | `!OK <seq>` |
| `!END` | Проверка размера и CRC, завершение | `!OK STORED <bytes>` |
| `!ABORT` | Прерывание текущей записи | `!OK ABORTED` |
| `!RM flash <path>` | Удаление файла | `!OK` |
| `!APPS` | Состояния созданных апплетов | `!OK name=state,...` |
| `!START <name>` | Запуск апплета | `!OK` |
| `!STOP <name>` | Остановка апплета | `!OK` |
| `!BOOT [normal\|safe]` | Чтение или выбор boot mode | `!OK mode=...` |
| `!REBOOT` | Перезагрузка устройства | `!OK` |

Ошибки имеют вид `!ERR <reason>\n`.

### 6.2. Файловые команды

Единственный volume — `flash`; он соответствует SPIFFS, смонтированной в `/storage`.

Последовательность записи:

```text
!PUT flash apps/profile.bin 5 3610a686
!D 0 3610a686 aGVsbG8=
!END
```

* `size` — десятичное число байт.
* CRC-32 передаётся hex-строкой.
* Данные `!D` кодируются base64.
* Чанки принимаются строго по порядку.
* При неверном CRC чанка данные не записываются.
* При неверном итоговом размере или CRC незавершённый файл удаляется.
* `!LS flash` показывает содержимое корня `/storage`.
* Пути передаются относительно `/storage`.

### 6.3. Ограничения lifecycle-команд

* `!STOP uart`, `!STOP rpc`, `!STOP mqtt`, `!STOP coap` запрещены; ответ — `!ERR stop via applet RPC, not console`.
* Транспорт переключается только через RPC `applet/transport.set`.
* Управление консольными апплетами выполняется RPC `applet`, чтобы команда не уничтожила собственный канал ответа.

---

## 7. RPC `cmd`

RPC `cmd` предоставляет фильтрованный доступ к общей консоли. На платформе это подвкладка **Console** вкладки Applets (одинаково для embed и STM32).

Запрос:

```json
{ "id": "20", "method": "cmd", "params": { "line": "APPS" } }
```

Ответ:

```json
{
  "id": "20",
  "code": 0,
  "message": "ok",
  "data": {
    "text": "!OK iot=running,coap=running,rpc=running\n"
  }
}
```

Поле `data.text` **обязательно** (Cogitor UI читает его). Допустимо дублировать то же значение в deprecated `data.reply` для старых клиентов.

Правила:

* метод доступен только при запущенном апплете `rpc`;
* разрешены `PING`, `LS`, `RM`, `APPS`, `START`, `STOP`, `BOOT`;
* быстрые кнопки UI платформы: `PING`, `APPS`, `LS flash`, `LS flash apps`, `LS sd`, `BOOT` (остальные — свободный ввод, в пределах allow-list);
* `REBOOT` запрещён через `cmd`;
* потоковые команды `PUT`, `D`, `END`, `ABORT` запрещены через `cmd`;
* для передачи файлов платформа использует `applet/install-*`;
* запрещённая команда возвращается в `data.text` как `!ERR command not allowed over RPC\n`;
* пустая, слишком длинная (>300 байт в UI; на устройстве ≤317) или некорректная строка → `400 bad line`;
* остановленный `rpc` возвращает `503 rpc applet is not running`.

Отдельный штатный RPC `reboot` следует использовать для удалённой перезагрузки. Консольная команда `!REBOOT` предназначена только для UART.

---

## 8. Ошибки

| Code | Пример `message` | Значение |
|---|---|---|
| `0` | `ok`, `scheduled` | Успех |
| `400` | `invalid name`, `bad value`, `unknown property`, `bad line`, `builtin always present`, `update not supported` | Неверные параметры / запрещено для kind |
| `404` | `unknown applet`, `not installed`, `unknown action`, `mqtt not built` | Объект или действие отсутствуют |
| `408` | timeout | Платформа не получила ответ вовремя |
| `409` | `already exists`, `refs > 0`, `out of memory`, `use transport.set`, `transport applet`, `always on` | Конфликт состояния |
| `422` | `chunk crc mismatch`, `file crc mismatch`, `size mismatch` | Повреждение или неполнота передаваемых данных |
| `500` | `config write failed`, `write_begin failed`, `write_chunk failed`, `write_end failed` | Ошибка устройства или SPIFFS |
| `501` | `not implemented` | External `update` stub |
| `503` | `rpc applet is not running`, `applet runtime busy` | Требуемый runtime временно недоступен |

Для `install-*` RPC-оболочка возвращает `code: 0`, если строка была передана консольному parser. Результат самой файловой операции находится в `data.text` (и опционально `data.reply`) и может начинаться с `!ERR`. Платформа обязана проверять и `code`, и текст ответа.

При `408` после `transport.set` нельзя сразу считать переключение неуспешным: устройство уходит в reboot после `scheduled`. Платформа повторно проверяет `reported.transport.active` после нового connect.

---

## 9. Хранилище

* Файловое хранилище — SPIFFS, точка монтирования `/storage`.
* Console volume `flash` всегда означает `/storage`.
* Раздел `storage` **не зашифрован flash encryption**.
* SPIFFS не используется как источник динамического исполняемого кода.
* Код всех апплетов находится в образе прошивки.
* NVS namespace `applets` хранит локальный автозапуск и выбранный транспорт.
* Удаление или запись файла в `/storage` не создаёт, не запускает и не уничтожает builtin-апплет.

SPIFFS нельзя монтировать на flash-encrypted partition в используемой конфигурации ESP-IDF. Разделы приложения и OTA могут оставаться зашифрованными; `storage` остаётся plaintext.

---

## 10. Требования к UI платформы

Вкладка Applets **одна и та же** для embed и STM32. Семейство определяется по `reported.transport`, но chrome (List / Console / Install / Details) не скрывается из‑за семейства. Опциональные элементы появляются только по возможностям устройства.

### 10.1. Вкладка Applets

Вкладка видна, если `reported.features` содержит `applets`.

Подвкладки:

| Sub-view | Когда |
|---|---|
| List | всегда |
| Console | всегда (RPC `cmd`; на устройстве нужен running `rpc`) |

Сводка на List:

* `Running: N / Total` (по wire-state `running`);
* `Applets RAM: X KB`;
* чипы транспорта при `transport.available.length > 0`;
* при `transport.set` — предупреждение о кратком offline / reboot.

Таблица (всегда): Name, Kind, Version, State, RAM, Refs, Actions. Role можно показать в Details.

Действия (capability-based, не family-based):

| Условие | Actions |
|---|---|
| любой ряд | Details |
| transport (`name` ∈ `transport.available` / active) | без Start/Stop — только Switch transport сверху |
| `state=missing` + `kind=external` | Create (когда external появятся) |
| `stopped`, `kind=external`, не `iot` | Update (модалка `install-*`) + Start + Remove |
| `stopped`, `kind=builtin`, не `iot` | только Start (`create`/`destroy`/`update` запрещены — builtin всегда в образе) |
| `running`, не transport/core-guard | Stop + Restart |
| `name=iot` или active transport / `refs>0` | Stop/Restart disabled с reason |

Кнопки шапки List:

* **Install / Update** — всегда (модалка → `install-*`; для embed пишет SPIFFS, см. §5.9);
* **Refresh** — `applet/list`.

UI **не** показывает: установку по URL, поля подписи, Wasm editor. Для `lua` — editor + `source-*` (§5.10).

### 10.2. Детали апплета

`applet/info`: имя, kind, role, версия, state, RAM, refs, manifest, config.

Текущий Cogitor:

* identity + форма из `manifest.properties` (§5.7 схема) через общий `PluginForm`:
  * `boolean`→checkbox, `enum`→select, `object`/`array`/`time`/`timezone` — вложенный UI;
  * неизвестный `type` **скрывается** (запрещено `String(object)` → `[object Object]`);
  * сохранение через `applet/config-set` (лимит JSON 2048 байт); `timezone: ""` = platform/local;
* Remove только для `kind=external` (и не `running`); для `builtin` кнопки Destroy/Remove нет;
* `manifest.ui` (§5.8) — опциональный контракт на будущее; не блокирует Details, если `ui` нет или type неизвестен.

### 10.3. Console

Общая подвкладка Applets (не только окно апплета `rpc`):

* ввод строки → RPC `cmd` → показ `data.text`;
* quick: `PING`, `APPS`, `LS flash`, `LS flash apps`, `LS sd`, `BOOT`;
* без `REBOOT` и streaming (`PUT`/`D`/…) в UI;
* файлы — только через Install / `install-*`;
* история сессии только в браузере.

### 10.4. Offline / read-only

Offline или роль viewer: последние `reported.apps` / `transport` read-only; RPC, Console, Install недоступны.

---

## 11. Приёмка

1. Features только из набора `applets`, `rpc`, `uart`; транспорты в `transport{}`.
2. Нет отдельных апплетов `ota`/`metrics`/`ntp`/`logs`; фичи `iot` — compile-time `COGITOR_IOT_*` + runtime `*Enabled`; форма только из `manifest.properties`.
3. `list`/`status`/`info`/`reported.apps` — состояния `running`/`stopped`/`failed`; платформа принимает `enabled`/`disabled` как aliases (их шлёт текущая прошивка).
4. Builtin `create`/`destroy` → `400 builtin always present`; Core `stop` → `409 always on`.
5. `update` builtin → `400`; external → `501`; файлы — `install-*` с `path` или `file=app|json`.
6. `transport.set` → NVS + reboot; после boot один активный транспорт; UI не трактует `408` как окончательный fail.
7. CoAP Observe восстанавливается после connect.
8. Три пропущенных heartbeat → offline.
9. RPC одинаков на MQTT и CoAP.
10. UART и `cmd` совпадают на разрешённых командах; `cmd` режет `REBOOT`/streaming; ответ в `data.text`.
11. `cmd`/`install-*` → `503`, если `rpc` stopped.
12. `install-*` — чанки ≤192 B, CRC-32, size ≤65536; не меняет lifecycle builtins.
13. `storage` не flash-encrypted; SPIFFS `/storage`.
14. Ротация token отклоняет старую DTLS-PSK.
15. UI Applets: List + Console + Install; для `lua` — Details editor + `source-*` (§5.10).
16. `manifest.ui` (abi ≥ 2): `editor` обязателен к поддержке платформой, если applet в `list` и `lang=lua`.
17. Один скрипт `main.lua` ≤ 16 KiB; bindings §5.11; ошибка скрипта не роняет устройство.

---

## 12. Открытые вопросы платформы

1. Какая серверная реализация DTLS 1.2 PSK и CoAP Observe используется в production?
2. Хранит ли платформа очередь Observe-нотификаций для временно offline-устройства и каков TTL?
3. Нужны ли ограничения разрешённых путей `install-begin.path` на стороне устройства и платформы?
4. Нужна ли будущая атомарная запись через временный файл и rename для замены пользовательских данных?
5. Достаточны ли три heartbeat и примерно 180 с до статуса offline?

---

## 13. Ссылки

* Базовый MQTT-протокол: `docs/iot-platform-mqtt-spec.md`.
* OTA прошивки: `docs/ota.md`.
* Архитектура проекта: `docs/architecture.md`.
* Обзор апплетов и консоли: `README.md`, разделы Applets и Storage & partitions.
