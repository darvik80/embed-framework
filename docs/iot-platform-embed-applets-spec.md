# ТЗ для Cogitor IoT Platform: Applets и CoAP-транспорт

> Редактор скриптов (features `script` / `lang:*`, RPC `source-*`):  
> **[iot-platform-script-editor-spec.md](./iot-platform-script-editor-spec.md)**.

Версия: черновик v1 · Прошивка: `embed-framework` (ESP32-S3, ESP-IDF 5.5) · Аналог на STM32 (`hello-stm32f4`) используется только как источник идей. Протокол здесь **новый**, его не нужно переносить 1:1.

Документ описывает контракт между прошивкой и платформой. Внутреннее устройство прошивки в ТЗ не нужно.

---

## 1. Цель и границы v1

**Цель.** Платформа видит у устройства два вида апплетов, управляет их жизненным циклом, устанавливает скриптовые апплеты с подписью и переключает транспорт между **MQTT** и **CoAP**.

**Входит в v1:**
* Транспорт **CoAP полностью**: DTLS-PSK, POST-uplink, Observe-downlink, heartbeat вместо LWT.
* Апплеты `builtin` (вшиты в прошивку, создаются и уничтожаются RPC).
* Апплеты `script` на Lua (установка по URL, проверка SHA-256 и подписи, запуск/остановка).
* RPC `applet` и `transport.set`.
* Вкладка **Applets** в UI платформы.

**Не входит в v1:**
* WASM, Python (зарезервированы в поле `lang`, но не обязательны).
* Консоль `cmd` через UART (не используется на ESP32 в этой прошивке).
* Установка прошивки (`fw`) через applets. OTA прошивки остаётся в `v1/o/*` как сейчас.
* Chunk-установка через RPC (как в STM32-спеке). Вместо неё установка по URL.
* Подпись прошивки Secure Boot. Её делает сторона проекта `embed-framework`. Платформа хранит и раздаёт уже подписанный бинарь OTA и приватного ключа Secure Boot не получает. Подпись script-апплетов (§8) — отдельная, её платформа делает сама.

---

## 2. Термины

| Термин | Значение |
|---|---|
| **builtin applet** | Код вшит в прошивку. Может быть создан (`create`) и уничтожен (`destroy`) RPC. Примеры: `metrics`, `led`, `ota`, `coap`, `mqtt`. |
| **transport applet** | Особый `builtin` с ролью `transport`. Сейчас их два: `coap` и `mqtt`. Только один активен. |
| **script applet** | Скрипт на Lua, установленный на устройство. Хранится в `/storage/apps/<name>/`. Создаётся `install`, удаляется `remove`. |
| **kid** | Идентификатор ключа подписи. Позволяет ротацию ключей. |

---

## 3. Обнаружение поддержки (feature detection)

Устройство публикует в **reported**:

```json
{
  "features": [
    "applets",
    "transport-coap",
    "transport-mqtt",
    "script",
    "lang:lua",
    "lang:wasm"
  ],
  "script": { "langs": ["lua", "wasm"], "editable": true },
  "transport": { "active": "coap", "available": ["coap", "mqtt"] },
  "apps": {
    "coap":    { "kind": "builtin", "state": "running", "ram": 10468, "version": "1.0.0" },
    "metrics": { "kind": "builtin", "state": "running", "ram": 2292,  "version": "1.0.0" },
    "thermo":  { "kind": "script",  "state": "stopped", "ram": 0,     "version": "0.3.1" }
  }
}
```

**Правила:**
* Вкладка **Applets** видна, если `reported.features` содержит `"applets"`.
* Редактор скриптов в вебморде (открыть / править / сохранить→install) — если `"script"` в `features`.
  Языки редактора: наличие `"lang:lua"` / `"lang:wasm"` (дублируется в `reported.script.langs`).
  `reported.script.editable: true` — устройство принимает `install` с исходником/артефактом.
* `reported.apps` — отчёт о состоянии, **не** источник правды. Устройство **не** применяет `desired.apps`. Старое значение на платформе не запускает апплет после перезагрузки. Запуск и остановка только через RPC `applet`.
* Автозапуск хранится на устройстве (NVS, namespace `applets`). Платформа его не задаёт.
* `reported.apps` обновляется при изменении состояния и не реже раза в 5 минут.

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

**Правила:**
* Платформа обязана отклонить DTLS-сессию с неизвестным identity.
* PSK — 32 байта случайных данных. Платформа отдаёт его в `dtls.psk` вместе с `identity` и `uri` (`coaps://<host>:5684`).
* Ротация (`rotate_device_token`) меняет и токен MQTT, и PSK. Старая DTLS-сессия отклоняется. Устройство переподключается с новыми данными.
* Платформа уже отдаёт `dtls` в ответе `create_device`: endpoint `coaps://iot-mqtt.cogitor.dev:5684`, identity `{product}.{device}`.

### 4.2. Uplink: POST

Путь ресурса совпадает с **короткой** формой MQTT-топика (`v1/t` → `/v1/t`). Тело — JSON, как в MQTT-спецификации (`id`, `code`, `message`, `data` и т. д.).

| Назначение | CoAP | Эквивалент MQTT |
|---|---|---|
| Heartbeat / presence | `POST /v1/s` | `v1/s` (LWT) — см. §4.4 |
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

**Тип сообщения:** `CON` для всех uplink. Ответ `2.04 Changed` означает приём. Ошибка сервера — `5.xx`, устройство повторяет с backoff.

### 4.3. Downlink: Observe

Downlink через **Observe** (RFC 7641). Устройство подписывается GET-запросом с `Observe: 0` на ресурсы:

| Ресурс | Эквивалент MQTT |
|---|---|
| `/v1/a/upd` | `v1/me/a/upd` (desired) |
| `/v1/r/cmd` | `v1/me/r/req` (RPC) — **not** `/v1/r/req` |
| `/v1/o/upd` | `v1/me/o/upd` (OTA update/cancel) |

> Платформа (prod) регистрирует Observe только на эти три ресурса. Пути `a/res`, `r/req`, `r/cres`, `n/res`, `o/can` из раннего черновика **не** обслуживаются CoAP-сервером.

**Правила:**
* После reboot и после смены транспорта устройство переподписывается. Платформа не хранит observe-состояние дольше сессии.
* Notification содержит JSON того же вида, что и MQTT-payload.
* Устройство offline во время нотификации: поведение очереди (хранить ли, сколько времени) не определено. Открытый вопрос §12.2.

### 4.4. Presence без LWT

В CoAP нет Last Will. Поэтому presence строится на heartbeat:

* Устройство отправляет `POST /v1/s` с `{"id":"<n>","online":true,"ts":<ms>}` каждые **60 с** (по умолчанию, конфигурируемо 30–300 с).
* Между heartbeat — CoAP **ping** (пустое CON-сообщение) для поддержки NAT-сессии.
* Платформа помечает устройство **offline**, если пропущено **3 heartbeat подряд** (по умолчанию ~180 с).

**Следствие для UI:** для CoAP-устройства переход в `offline` занимает до ~3 минут. Для MQTT — почти мгновенно (LWT). UI должен показывать это в подсказке.

### 4.5. RPC-семантика

* Конверт RPC идентичен MQTT: `{ "id", "method", "params" }`, ответ `{ "id", "code", "message", "data" }`.
* Таймаут 30 с, `408` при отсутствии ответа (как в MQTT).
* Коды ошибок — таблица §6.4 MQTT-спеки плюс коды §6.4 этого ТЗ.
* **Блочная передача (RFC 7959)** обязательна для тел больше **1 КБ**. Платформа при отправке payload > 1 КБ использует Block2/Block1. Устройство принимает Block1 для downlink.

### 4.6. Один активный транспорт

* Решено: транспорты **самоисключающие**. Одновременно у устройства одна сессия: MQTT или CoAP.
* Переключение через RPC `applet` `transport.set` (см. §5.6): устройство сначала закрывает текущий транспорт, затем открывает новый.
* Во время переключения устройство может быть `offline` до 30 с.
* Платформа не держит две активные сессии одного устройства. Если пришла вторая сессия (например, после сбоя), старая закрывается, активным считается транспорт из `reported.transport.active`. Политика при гонке — §12.3.

---

## 5. RPC `applet`

Все вызовы: `method: "applet"`, поле `params.action`.

### 5.1. `list`

```json
{ "id": "1", "method": "applet", "params": { "action": "list" } }
```

Ответ `data`:
```json
{
  "applets": [
    { "name": "coap",   "kind": "builtin", "state": "running", "ram": 10468, "refs": 1, "version": "1.0.0" },
    { "name": "thermo", "kind": "script",  "state": "stopped", "ram": 0,     "refs": 0, "version": "0.3.1" }
  ]
}
```

| Поле | Тип | Описание |
|---|---|---|
| `name` | string | `[a-z0-9_-]{1,15}` |
| `kind` | enum | `builtin` \| `script` |
| `state` | enum | `running` \| `stopped` \| `failed` \| `missing` |
| `ram` | number | байт, `0` если остановлен |
| `refs` | number | сколько запущенных апплетов зависят от этого |
| `version` | string | semver из манифеста; для builtin без манифеста — `"1.0.0"` |

### 5.2. `info`

```json
{ "id": "2", "method": "applet", "params": { "action": "info", "name": "thermo" } }
```

Ответ `data`:
```json
{
  "name": "thermo", "kind": "script", "state": "stopped", "ram": 0, "refs": 0,
  "manifest": {
    "title": "Thermo logger",
    "version": "0.3.1",
    "description": "Reads sensor, publishes telemetry every N seconds",
    "lang": "lua",
    "abi": 1,
    "exports": [],
    "deps": [],
    "properties": [
      { "key": "periodS", "type": "number", "label": "Period, s", "default": 30, "min": 5, "max": 3600 },
      { "key": "logLevel", "type": "enum", "label": "Log level", "values": ["debug","info","warn","error"], "default": "info" }
    ]
  },
  "config": { "periodS": 60 }
}
```

* `config` отсутствует, если на устройстве нет сохранённого конфига. Тогда UI использует `default` из манифеста.
* Для `builtin` апплета `manifest` приходит с `kind: "builtin"` и может иметь пустой `properties`.

### 5.3. `status`

```json
{ "id": "3", "method": "applet", "params": { "action": "status" } }
```

Ответ: `{ "apps": { "<name>": "<state>", ... } }`. Нужен для быстрого опроса без `list`.

### 5.4. `create` / `destroy` (только `builtin`)

```json
{ "id": "4", "method": "applet", "params": { "action": "create", "name": "led" } }
{ "id": "5", "method": "applet", "params": { "action": "destroy", "name": "led" } }
```

* `create` — создаёт экземпляр из фабрики прошивки. Ошибка `404 unknown builtin`, если фабрики с таким именем нет. Ошибка `409 already exists`, если апплет уже создан.
* `destroy` — освобождает ресурсы. `409 stop applet before destroy`, если он запущен. `409 transport applet`, если это активный транспорт.
* Список доступных фабрик отдаёт `list` (с `state: "missing"` для не созданных).

### 5.5. `start` / `stop` / `restart`

```json
{ "id": "6", "method": "applet", "params": { "action": "start", "name": "thermo" } }
```

* `start` загружает апплет (builtin — инициализирует, script — загружает Lua) и обновляет автозапуск.
* `stop` выгружает. `409` при `refs > 0`, при `kind: transport` и активном транспорте, или при `destroy` в процессе.
* `restart` = `stop` + `start`.
* Ошибка загрузки: `409` с текстом причины (например, `out of memory`).
* Для транспорта `stop` и `restart` не выполняются напрямую — только через `transport.set`.

### 5.6. `transport.set`

```json
{ "id": "7", "method": "applet", "params": { "action": "transport.set", "transport": "mqtt" } }
```

Ответ: `code: 0`, `message: "scheduled"`. Переключение выполняется через ~400 мс, после отправки ответа. Устройство на время переключения может быть `offline`.

### 5.7. `install` (script applet)

Установка по URL. Устройство само скачивает артефакт по HTTPS.

```json
{
  "id": "8",
  "method": "applet",
  "params": {
    "action": "install",
    "name": "thermo",
    "url": "https://cdn.example.com/apps/thermo-0.3.1.lua",
    "sha256": "9f2c…(64 hex)",
    "size": 4305,
    "signature": "MEUCIQ…(base64, DER ECDSA P-256)",
    "kid": "platform-2026-01",
    "manifestUrl": "https://cdn.example.com/apps/thermo-0.3.1.json",
    "manifestSha256": "…(64 hex)",
    "manifestSignature": "MEYCIQ…(base64, DER ECDSA P-256)"
  }
}
```

**Ответ:** `code: 202`, `message: "accepted"`, `data: { "job": "install-thermo-1" }`.

**Опрос статуса:** `{ "action": "install-status", "job": "install-thermo-1" }`. Ответ `data`:
```json
{ "job": "install-thermo-1", "stage": "download", "progress": 40, "error": null }
```
`stage`: `download` → `verify` → `write` → `done` | `failed`. Опрос раз в 2 с.

**Правила:**
* Апплет с таким именем должен быть `stopped`. Иначе `409 stop applet before install`.
* `size` ≤ **64 КБ** (ограничение v1).
* `kind`, `lang`, `abi` берутся из манифеста. `builtin` установить нельзя (`409 cannot install builtin`).
* Устройство сверяет `sha256` и подпись `signature` по ключу `kid` до записи в рабочий путь. Ошибка → файл не появляется.
* Старый артефакт не трогается до успешного `done`. Запись атомарная (временный файл + rename).
* Установка не меняет автозапуск. Для запуска — `start`.
* Прервать установку: `install-abort` с `job`. Устройство удаляет временный файл.

### 5.8. `remove` (только `script`)

`{ "action": "remove", "name": "thermo" }`. `409 stop applet before remove`, если запущен. `404`, если не установлен. Удаляет каталог `/storage/apps/<name>/`.

### 5.9. `config-get` / `config-set`

```json
{ "id": "9", "method": "applet", "params": { "action": "config-set", "name": "thermo", "config": { "periodS": 120 } } }
```

* Ключи вне `manifest.properties` → `400 unknown property`.
* Тип и диапазон проверяются по `type`, `values`, `min`, `max`. Ошибка → `400 bad value`.
* Конфиг сохраняется атомарно. Применяется при следующем `start`/`restart`.
* Размер конфига ограничен **2 КБ**.

### 5.10. `source-get` / `source-begin` / `source-chunk` / `source-commit` (редактор)

RPC params ≤ ~1.2 КБ → контент **чанками** (≤ **384** байт decoded / чанк, `encoding: base64`).

**Выгрузка** (открыть в редакторе):
```json
{ "action": "source-get", "name": "thermo", "offset": 0, "max": 384 }
```
`data`:
```json
{
  "name": "thermo", "lang": "lua", "encoding": "base64",
  "size": 1200, "sha256": "…", "offset": 0, "length": 384, "eof": false,
  "content": "…", "manifest": { … }
}
```
Повторять с `offset += length`, пока `eof: true`. `manifest` только при `offset: 0`.

**Загрузка** (сохранить из редактора; апплет должен быть `stopped`):
```json
{ "action": "source-begin", "name": "thermo", "lang": "lua", "size": 1200, "sha256": "…64 hex" }
{ "action": "source-chunk", "name": "thermo", "offset": 0, "data": "<base64>" }
{ "action": "source-commit", "name": "thermo", "manifest": { "name":"thermo", "lang":"lua", … } }
```
`source-abort` сбрасывает незавершённую загрузку. После `commit` устройство пишет `main.lua`/`main.wasm`, проверяет sha256, делает `adopt`.

Альтернатива без чанков: `install` по HTTPS URL (CDN/каталог платформы).

---

## 6. Ошибки

### 6.1. Сводка кодов

| Code | message (пример) | Значение |
|---|---|---|
| `0` | `ok` / `scheduled` | Успех |
| `202` | `accepted` | Установка принята, см. `install-status` |
| `400` | `unknown property` / `bad value` / `invalid name` | Неверные параметры |
| `404` | `unknown builtin` / `not installed` / `unknown action` | Нет объекта или действия |
| `408` | — | Таймаут (на стороне платформы) |
| `409` | `stop applet before install/remove/destroy` / `refs > 0` / `out of memory` / `transport applet` / `cannot install builtin` / `already exists` | Конфликт состояния |
| `422` | `sha256 mismatch` / `signature invalid` / `size mismatch` / `unknown kid` | Артефакт не прошёл проверку |
| `500` | `storage write failed` / `download failed` | Ошибка устройства |
| `503` | `applet runtime busy` | Runtime не готов (например, загрузка) |

### 6.2. Поведение UI при ошибках

* `409 out of memory` при `start` — подсказка: «Перезагрузите устройство: память фрагментирована».
* `422` при `install` — не повторять автоматически. Показать `kid` и `sha256` для диагностики.
* `408` при `transport.set` — не означает провал. Проверить `reported.transport.active` через 60 с.

---

## 7. Манифест script applet

Файл `<name>-<version>.json`, поля:

| Поле | Тип | Обязательно | Описание |
|---|---|---|---|
| `name` | string | да | `[a-z0-9_-]{1,15}`, совпадает с именем установки |
| `title` | string | да | Название в UI |
| `version` | string | да | semver |
| `kind` | `"script"` | да | |
| `lang` | `"lua"` \| `"wasm"` | да | только языки из `features` (`lang:lua` / `lang:wasm`) или `reported.script.langs` |
| `abi` | number | да | Версия ABI API для скриптов. Прошивка отклонит, если не поддерживает. |
| `minFirmware` | string | нет | Минимальная версия прошивки |
| `description` | string | нет | |
| `exports` | string[] | нет | Имена, которые апплет экспортирует другим |
| `deps` | string[] | нет | Имена апплетов, которые нужны до запуска |
| `properties` | object[] | нет | См. §5.2 |

Артефакт — один Lua-файл (`main.lua`). Размер ≤ 64 КБ.

---

## 8. Подпись

* Алгоритм: **ECDSA P-256 + SHA-256** (`signAlg` не передаётся, фиксирован).
* Подпись вычисляется по **сырым байтам** артефакта (то, что скачивает устройство), не по манифесту и не по base64.
* Манифест подписывается отдельно: `manifestSignature` по байтам манифеста, `manifestSha256` — их хэш. Устройство проверяет оба до записи.
* `kid` выбирает публичный ключ, вшитый в прошивку. Список `kid` поставляется вместе с прошивкой.
* Приватный ключ хранится **только** на платформе (KMS или аналог). В репозиторий и логи не попадает.
* Ротация: новый `kid` добавляется в прошивку до того, как платформа начнёт его использовать. Старый `kid` удаляется только после обновления парка устройств.

---

## 9. Каталог апплетов (платформа)

### 9.1. Модель данных

Для каждого `product`:
* `applet`: `name`, `kind`, `lang`, `title`, `description`.
* `applet_version`: `applet_id`, `version`, `size`, `sha256`, `signature`, `kid`, `artifact_url`, `manifest_url`, `manifest_sha256`, `abi`, `created_at`, `changelog`.

### 9.2. Загрузка

* Пользователь загружает `.lua` + `.json` в UI (или через API).
* Платформа считает `sha256`, валидирует манифест (§7), **подписывает** артефакт и манифест приватным ключом, сохраняет в артефакт-хранилище (`artifact_url` — HTTPS, с именем, включающим `sha256`).
* Перезапись существующей версии запрещена. Новая версия — новая запись.

### 9.3. Установка на устройство

* В UI выбирается версия из каталога → платформа вызывает `install` с полями из `applet_version`.
* Перед `install` платформа вызывает `applet` `info` (или `list`), проверяет `state: stopped` и предлагает `Stop`.
* Прогресс — `install-status` каждые 2 с.

### 9.4. Обновление

* Если `reported.apps[name].version` < версии в каталоге, показать **Update available**.

---

## 10. UI: вкладка Applets

Видна при `"applets"` в `reported.features`.

### 10.1. Сводка
* `Running: N / Total`.
* `Applets RAM: X KB` (сумма `ram` по запущенным).
* Блок **Transport**: активный (`coap` / `mqtt`) и кнопка переключения. Переключение показывает подтверждение с текстом «Устройство может быть offline до 30 с».

### 10.2. Таблица апплетов

| Колонка | Источник |
|---|---|
| Name | `list.name` |
| Kind | badge `builtin` / `script` |
| Version | `info.manifest.version` (или `reported.apps[name].version`) |
| State | badge `running` / `stopped` / `failed` / `missing` |
| RAM | `list.ram` |
| Refs | `list.refs` |
| Actions | см. ниже |

**Кнопки по типу:**

| Тип | Start | Stop | Restart | Create | Destroy | Install/Update | Remove |
|---|---|---|---|---|---|---|---|
| builtin, stopped, не создан | — | — | — | да | — | — | — |
| builtin, stopped, создан | да | — | — | — | да | — | — |
| builtin, running | — | да* | да* | — | — | — | — |
| script, stopped | да | — | — | — | — | да | да |
| script, running | — | да* | да* | — | — | — | — |
| transport (активный) | — | **нет** | **нет** | — | — | — | — |

`*` — отключено при `refs > 0` (подсказка: «Used by N running applet(s)»).

### 10.3. Drawer деталей
* Вызов `info` по клику.
* Поля `title`, `version`, `description`, `exports`, `deps` (кликабельные бейджи).
* Форма по `properties`: `boolean` → Switch, `enum` → Select, `number` → NumberInput (с `min`/`max`), `string` → TextInput. Значения из `config ?? default`.
* Кнопка **Save** → `config-set`.

### 10.3a. Редактор скрипта (вебморда)
Полный контракт: [iot-platform-script-editor-spec.md](./iot-platform-script-editor-spec.md).  
Кратко: `"script"` + `lang:lua|wasm` → Edit; Open=`source-get`; Save=`source-begin|chunk|commit` (§5.10).

### 10.4. Offline
* Read-only: показываются последние `reported.apps` с пометкой «last seen …».
* Все действия (`start`, `install`, `transport.set`) недоступны.

### 10.5. Вне v1
* Консоль (`cmd`).
* Логи апплета (только через общий `v1/l`).

---

## 11. Приёмка

1. Устройство с CoAP: `reported.features` содержит `applets`, вкладка видна.
2. `list` / `info` / `status` возвращают данные за < 2 с.
3. `create`/`destroy` builtin. Повторный `create` → `409`.
4. `install` script-апплета: успешная установка, `422` при неверной подписи и при неверном `sha256`, старый артефакт не тронут при сбое.
5. `start`/`stop`/`restart` script-апплета. `stop` при `refs > 0` → `409`.
6. `transport.set` mqtt ↔ coap. Presence обновляется за < 3.5 мин после переключения на CoAP.
7. Heartbeat: пропуск 3 подряд → `offline`.
8. Блочная передача: RPC с payload > 1 КБ проходит.
9. Ротация токена: старая PSK-сессия отклоняется.

---

## 12. Открытые вопросы для команды платформы

1. **DTLS-PSK сервер.** Какая реализация (например, `pion/dtls` в Go)? Поддерживается ли PSK с DTLS 1.2 и CoAP-шлюз в текущей архитектуре?
2. **Observe.** Поддерживает ли платформа Observe (RFC 7641) и хранит ли очередь нотификаций для offline-устройств? Сколько времени?
3. **Один активный транспорт.** Самоисключение решено (§4.6). Остаётся политика при гонке двух сессий одновременно. Рекомендация: закрыть старую, новую принять.
4. **Артефакт-хранилище.** Где хранятся `.lua` и манифесты (S3-совместимое, локальная файловая система)? Нужен ли CDN?
5. **Ключи подписи.** Один глобальный ключ или ключ на аккаунт? Кто управляет `kid`?
6. **Лимиты.** Подтвердить 64 КБ на артефакт и 2 КБ на config.
7. **Offline-presence.** 3 пропущенных heartbeat — приемлемо? Или нужен быстрый путь через `reboot`/`disconnect` сигнал от устройства?

---

## 13. Ссылки

* Базовый протокол: `docs/iot-platform-mqtt-spec.md` (этот репозиторий).
* OTA прошивки: `docs/ota.md`.
* Аналогичный ТЗ по STM32: `D:\Projects\cpp\stm32\hello-stm32f4\docs\iot-platform-applets-spec.md`. Используется только как источник идей по UI и RPC.
