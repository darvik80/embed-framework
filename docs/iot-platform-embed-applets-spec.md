# ТЗ для Cogitor IoT Platform: встроенные апплеты, консоль и CoAP

Версия: v3.2 · Прошивка: `embed-framework` (ESP32-S3, ESP-IDF 5.5)

Документ определяет контракт между прошивкой `embed-framework` и Cogitor IoT Platform. Builtin-апплеты встроены в образ; `Kind::External` зарезервирован (update stub). Файлы SPIFFS — данные, не исполняемый код.

---

## 1. Цель и границы

Платформа должна:

* обнаруживать поддержку апплетов и транспортов через reported-атрибуты;
* показывать builtin-апплеты `iot`, `led`, `mqtt`, `coap`, `uart`, `rpc`;
* включать/выключать обычные апплеты через RPC `applet` (`start`/`stop`);
* переключать единственный активный IoT-транспорт между MQTT и CoAP;
* предоставлять операторскую консоль через UART и фильтрованный RPC `cmd`;
* передавать файлы чанками в SPIFFS через общий консольный протокол;
* поддерживать CoAP binding: DTLS-PSK, POST uplink и Observe downlink.

В эту спецификацию не входят:

* полноценная установка/обновление external-апплетов (RPC `update` → `501`);
* установка файлов по URL и редактор исходного кода;
* проверка цифровой подписи загружаемых файлов;
* динамическая загрузка исполняемого кода из SPIFFS;
* апплет Lua и его UI (`editor`/`exec`) — отдельная будущая спецификация.

Действия `install-begin`, `install-chunk`, `install-end`, `install-abort` сохраняют обычный файл в SPIFFS.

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
| `iot` | core | builtin | Cloud features NTP/logs/metrics/OTA — compile-time + `config-get`/`config-set` |
| `led` | normal | builtin | WS2812: владеет `LedStripService` + RPC `led_attach`/`set_led`/… |
| `garland` | normal | builtin | Эффекты гирлянды (dependsOn=`led`); конфиг как plugin `led-garland` |
| `mqtt` | transport | builtin | IoT-транспорт MQTT |
| `coap` | transport | builtin | IoT-транспорт CoAP |
| `uart` | normal | builtin | Консоль UART |
| `rpc` | normal | builtin | Консоль через RPC `cmd` / `install-*` |

Отдельных апплетов `ota` / `metrics` / `ntp` / `logs` нет — всё внутри `iot`. Состав образа задаёт menuconfig Cogitor IoT → iot applet features (`COGITOR_IOT_*`); рантайм — `*Enabled` в config.

### 2.4. Жизненный цикл

После bootstrap у каждого зарегистрированного builtin есть экземпляр. Состояния на проводе:

* `enabled` — запущен;
* `disabled` — остановлен;
* `failed` — ошибка старта.

`start` / `stop` = enable / disable. Для builtin `create`/`destroy` → `400 builtin always present`. Автозапуск Normal в NVS. Desired `apps` не применяется.

Транспорты самоисключающие: активен только `mqtt` или `coap` (`transport.set` + reboot).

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
    "iot": "enabled",
    "coap": "enabled",
    "mqtt": "disabled",
    "led": "enabled",
    "uart": "enabled",
    "rpc": "enabled"
  }
}
```

### 3.1. Features

| Feature | Значение |
|---|---|
| `applets` | RPC `applet` и вкладка Applets |
| `rpc` | Апплет `rpc` и метод `cmd` |
| `uart` | UART-консоль |

Транспорты **не** дублируются в `features` — только в `transport.available`.

### 3.2. Apps и transport

* `reported.apps` — состояния всех экземпляров (`enabled`/`disabled`/`failed`).
* `reported.apps` — отчёт; платформа не пишет `desired.apps`.
* `reported.transport.active` / `available` — активный и собранные транспорты.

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
* Устройство отвечает до переключения, ждёт примерно 400 мс, закрывает текущий транспорт и открывает выбранный.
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
    { "name": "coap", "kind": "builtin", "role": "transport", "state": "enabled", "ram": 16384, "refs": 0, "version": "1.0.0" },
    { "name": "mqtt", "kind": "builtin", "role": "transport", "state": "disabled", "ram": 0, "refs": 0, "version": "1.0.0" },
    { "name": "led", "kind": "builtin", "role": "normal", "state": "enabled", "ram": 1024, "refs": 0, "version": "1.0.0" },
    { "name": "iot", "kind": "builtin", "role": "core", "state": "enabled", "ram": 3072, "refs": 0, "version": "1.0.0" }
  ]
}
```

| Поле | Тип | Описание |
|---|---|---|
| `name` | string | `[a-z0-9_-]{1,15}` |
| `kind` | string | `builtin` или `external` |
| `role` | string | `normal`, `transport`, `core` |
| `state` | enum | `enabled`, `disabled`, `failed` |
| `ram` | number | Оценка памяти; `0` если `disabled` |
| `refs` | number | Число зависимых апплетов |
| `version` | string | Версия |

### 5.2. `status`

```json
{ "id": "2", "method": "applet", "params": { "action": "status" } }
```

```json
{
  "apps": {
    "iot": "enabled",
    "led": "disabled",
    "mqtt": "disabled",
    "coap": "enabled",
    "uart": "enabled",
    "rpc": "enabled"
  }
}
```

### 5.3. `info`

```json
{ "id": "3", "method": "applet", "params": { "action": "info", "name": "rpc" } }
```

```json
{
  "name": "rpc",
  "kind": "builtin",
  "role": "normal",
  "state": "enabled",
  "ram": 2048,
  "refs": 0,
  "version": "1.0.0",
  "manifest": {
    "kind": "builtin",
    "abi": 2,
    "title": "RPC console",
    "exports": ["cmd"],
    "ui": {
      "layout": "split-v",
      "panels": [
        {
          "id": "term",
          "type": "console",
          "title": "Terminal",
          "bind": { "invoke": { "method": "cmd", "in": "line", "out": "reply" } }
        },
        {
          "id": "hist",
          "type": "history",
          "title": "Session",
          "bind": { "follow": "term" }
        }
      ]
    }
  }
}
```

При поддержке конфигурации ответ содержит `config`. Неизвестный `name` → `404 not installed`.

Полный контракт `manifest.ui` — §5.8.

### 5.4. `create` и `destroy`

Для **builtin** всегда `400 builtin always present` (экземпляр создаётся при boot).

Для **external** (когда появится): `create`/`destroy` управляют экземпляром; stub пока через `update` → `501`.

### 5.5. `start`, `stop`, `update`

```json
{ "id": "6", "method": "applet", "params": { "action": "start", "name": "led" } }
{ "id": "7", "method": "applet", "params": { "action": "stop", "name": "led" } }
{ "id": "8", "method": "applet", "params": { "action": "update", "name": "led" } }
```

* `start` / `stop` = enable / disable; Normal попадает в NVS autostart.
* `mqtt`/`coap`: `409 use transport.set`.
* `iot` (Core): `stop` → `409 always on`; NTP/logs/metrics/OTA через `config-set`.
* `update` на builtin → `400 update not supported`; на external → `501 not implemented`.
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
| `editor` | текст/код | зарезервирован; детали — будущая Lua-спека |

#### Invoke

Единый контракт вызова:

```json
{ "method": "cmd", "in": "line", "out": "reply" }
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

### 5.8. Передача файла: `install-*`

Этот контракт передаёт файл в SPIFFS `/storage`. Он не устанавливает исполняемый апплет, не проверяет формат исполняемого кода или цифровую подпись и не меняет автозапуск.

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

`path` задаётся относительно `/storage`. Если поле отсутствует, используется `apps/<name>.bin`.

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
* `crc32` чанка считается по декодированным байтам;
* CRC-32 всего файла задаётся в `install-begin`;
* `install-end` проверяет итоговые размер и CRC-32;
* `install-abort` закрывает передачу и удаляет незавершённый файл;
* ответ каждого шага содержит `data.reply` с ответом общей консоли.

Примеры `data.reply`:

```text
!OK READY
!OK 0
!OK STORED 4305
!OK ABORTED
```

Передача напрямую пишет целевой файл SPIFFS. Платформа не должна считать операцию атомарной заменой существующего файла и не должна использовать её для обновления исполняемого кода.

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

RPC `cmd` предоставляет фильтрованный доступ к общей консоли.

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
    "reply": "!OK iot=enabled,coap=enabled,rpc=enabled\n"
  }
}
```

Правила:

* метод доступен только при запущенном апплете `rpc`;
* разрешены `PING`, `LS`, `RM`, `APPS`, `START`, `STOP`, `BOOT`;
* `REBOOT` запрещён через `cmd`;
* потоковые команды `PUT`, `D`, `END`, `ABORT` запрещены через `cmd`;
* для передачи файлов платформа использует `applet/install-*`;
* запрещённая команда возвращается в `data.reply` как `!ERR command not allowed over RPC\n`;
* пустая, слишком длинная или некорректная строка возвращает RPC-ошибку `400 bad line`;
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

Для `install-*` RPC-оболочка возвращает `code: 0`, если строка была передана консольному parser. Результат самой файловой операции находится в `data.reply` и может начинаться с `!ERR`. Платформа обязана проверять и `code`, и `data.reply`.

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

### 10.1. Вкладка Applets

Вкладка видна, если `reported.features` содержит `applets`.

Сводка:

* `Enabled: N / Total`;
* `Applets RAM: X KB`;
* активный / доступные транспорты;
* предупреждение о возможном offline до 30 с при переключении.

Таблица: Name, Kind, Role, Version, State, RAM, Refs, Actions.

Кнопки:

* `Enable` — для `disabled` + role `normal`;
* `Disable` — для `enabled` + role `normal` (не transport/core);
* `Switch transport` — для неактивного `mqtt`/`coap`;
* `Update` — только `kind=external` (пока stub);
* без Create/Destroy для builtin;
* Disable отключена при `refs > 0`.

UI не показывает редактор исходного кода, установку по URL или поля подписи.

### 10.2. Детали / окно апплета

`applet/info`: имя, kind, role, версия, state, RAM, refs, manifest, config при `manifest.properties`.

Окно апплета строится по `manifest.ui` (§5.8):

* платформа следует `layout` и `panels`;
* нет `ui` → только identity + `properties`-форма;
* неизвестный panel `type` → пропуск / заглушка, окно не падает;
* `history` — клиентская сессия UI, без хранения на сервере/девайсе.

### 10.3. Console (`rpc`)

При feature `rpc` и апплете `rpc`: окно из манифеста — `console` + `history` (§5.3 / §5.8).

* команды через RPC `cmd` (`bind.invoke`);
* без `REBOOT` / streaming в UI; reboot — отдельный RPC; файлы — `install-*`;
* лента Session только в браузере/клиенте.

### 10.4. Offline

Последние `reported.apps` / `transport` read-only; RPC недоступны.

---

## 11. Приёмка

1. Features только из набора `applets`, `rpc`, `uart`; транспорты в `transport{}`.
2. Нет отдельных апплетов `ota`/`metrics`/`ntp`/`logs`; фичи `iot` — compile-time `COGITOR_IOT_*` + runtime `*Enabled`; форма только из `manifest.properties`.
3. `list`/`status`/`info` — состояния `enabled`/`disabled`/`failed` + `role`.
4. Builtin `create`/`destroy` → `400 builtin always present`; Core `stop` → `409 always on`.
5. `update` builtin → `400`; external → `501`.
6. `transport.set` → NVS + reboot; после boot один активный транспорт.
7. CoAP Observe восстанавливается после connect.
8. Три пропущенных heartbeat → offline.
9. RPC одинаков на MQTT и CoAP.
10. UART и `cmd` совпадают на разрешённых командах; `cmd` режет `REBOOT`/streaming.
11. `cmd`/`install-*` → `503`, если `rpc` disabled.
12. `install-*` — чанки ≤192 B, CRC-32; не меняет lifecycle builtins.
13. `storage` не flash-encrypted; SPIFFS `/storage`.
14. Ротация token отклоняет старую DTLS-PSK.
15. При `manifest.abi` ≥ 2 и наличии `ui` платформа рендерит панели по §5.8; `history` не требует серверного API.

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
