# ТЗ для Cogitor IoT Platform: встроенные апплеты, консоль и CoAP

Версия: v2 · Прошивка: `embed-framework` (ESP32-S3, ESP-IDF 5.5)

Документ определяет контракт между прошивкой `embed-framework` и Cogitor IoT Platform. Все апплеты в этой архитектуре встроены в прошивку. Загружаемые файлы являются данными и не исполняются как апплеты.

---

## 1. Цель и границы

Платформа должна:

* обнаруживать поддержку апплетов и доступных транспортов через reported-атрибуты;
* показывать встроенные апплеты `iot`, `ota`, `led`, `mqtt`, `coap`, `uart`, `rpc`;
* управлять созданием экземпляров и их жизненным циклом через RPC `applet`;
* переключать единственный активный IoT-транспорт между MQTT и CoAP;
* предоставлять операторскую консоль через UART и фильтрованный RPC `cmd`;
* передавать файлы чанками в SPIFFS через общий консольный протокол;
* поддерживать CoAP binding: DTLS-PSK, POST uplink и Observe downlink.

В эту спецификацию не входят:

* динамически загружаемые исполняемые апплеты;
* установка файлов по URL и редактор исходного кода;
* проверка цифровой подписи загружаемых файлов;
* динамическая загрузка исполняемого кода из SPIFFS.

Действия `install-begin`, `install-chunk`, `install-end`, `install-abort` сохраняют обычный файл в SPIFFS. Название `install-*` сохранено как часть RPC-контракта платформы; оно не означает установку или запуск скриптового движка.

---

## 2. Модель апплетов

### 2.1. Доступные апплеты

| Имя | Роль | Назначение |
|---|---|---|
| `iot` | обычный | Облачный клиент: NTP, logs, metrics (enable/period); конфиг через `config-get`/`config-set` |
| `ota` | обычный | OTA-обновление прошивки |
| `led` | обычный | Управление светодиодом |
| `mqtt` | transport | IoT-транспорт MQTT |
| `coap` | transport | IoT-транспорт CoAP |
| `uart` | console | Строковая консоль через UART |
| `rpc` | console | Та же консоль через RPC `cmd` и RPC-передачу файлов |

Наличие конкретного апплета зависит от сборки прошивки. Фабрика отсутствующего при компиляции модуля не публикуется.

### 2.2. Жизненный цикл

Фабрика встроенного апплета создаёт экземпляр в runtime. Состояния:

* `missing` — фабрика есть, экземпляр не создан;
* `stopped` — экземпляр создан, но не запущен;
* `running` — экземпляр запущен;
* `failed` — запуск завершился ошибкой.

Операции `create` и `destroy` управляют экземпляром встроенного апплета. `start` / `stop` — работой экземпляра. Отдельного `restart` нет: код уже в образе, повторный цикл при необходимости — `stop` → `destroy` → `create` → `start`. Запущенные обычные и консольные апплеты сохраняются в локальном списке автозапуска NVS. Desired-атрибут `apps` не применяется.

Транспортные апплеты самоисключающие: активен только `mqtt` или `coap`. Их нельзя напрямую останавливать или перезапускать; используется `transport.set`.

---

## 3. Обнаружение поддержки

Устройство публикует read-only reported-атрибуты:

```json
{
  "features": [
    "applets",
    "transport-mqtt",
    "transport-coap",
    "uart",
    "cmd"
  ],
  "transport": {
    "active": "coap",
    "available": ["mqtt", "coap"]
  },
  "apps": {
    "iot": "running",
    "coap": "running",
    "mqtt": "stopped",
    "ota": "running",
    "led": "running",
    "uart": "running",
    "rpc": "running"
  }
}
```

### 3.1. Features

| Feature | Значение |
|---|---|
| `applets` | Доступен RPC `applet` и вкладка Applets |
| `transport-mqtt` | В сборке есть транспорт `mqtt` |
| `transport-coap` | В сборке есть транспорт `coap` |
| `uart` | В сборке есть UART-консоль |
| `cmd` | В сборке есть апплет `rpc` и метод `cmd` |

Платформа не должна предполагать наличие feature, которого нет в массиве. Прошивка публикует только features из таблицы выше.

### 3.2. Apps и transport

* `reported.apps` содержит текущие состояния созданных экземпляров.
* Фабрики в состоянии `missing` видны через RPC `applet/list`, но могут отсутствовать в `reported.apps`.
* `reported.apps` — отчёт, а не источник команд. Платформа не пишет `desired.apps`.
* `reported.transport.active` — фактически активный транспорт.
* `reported.transport.available` строится по транспортным фабрикам текущей прошивки.
* Отчёт обновляется при изменении runtime и после подключения IoT-сервиса.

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
    { "name": "coap", "kind": "builtin", "state": "running", "ram": 16384, "refs": 0, "version": "1.0.0" },
    { "name": "mqtt", "kind": "builtin", "state": "stopped", "ram": 0, "refs": 0, "version": "1.0.0" },
    { "name": "led", "kind": "builtin", "state": "missing", "ram": 0, "refs": 0, "version": "1.0.0" }
  ]
}
```

| Поле | Тип | Описание |
|---|---|---|
| `name` | string | `[a-z0-9_-]{1,15}` |
| `kind` | string | В этой архитектуре всегда `builtin` |
| `state` | enum | `running`, `stopped`, `failed`, `missing` |
| `ram` | number | Оценка памяти в байтах; `0` для `stopped` и `missing` |
| `refs` | number | Число запущенных зависимых апплетов |
| `version` | string | Версия встроенного апплета |

### 5.2. `status`

```json
{ "id": "2", "method": "applet", "params": { "action": "status" } }
```

Ответ:

```json
{
  "apps": {
    "iot": "running",
    "ota": "running",
    "led": "stopped",
    "mqtt": "stopped",
    "coap": "running",
    "uart": "running",
    "rpc": "running"
  }
}
```

`status` — компактный опрос. Для полей `ram`, `refs`, `version` используется `list`.

### 5.3. `info`

```json
{ "id": "3", "method": "applet", "params": { "action": "info", "name": "rpc" } }
```

Пример ответа:

```json
{
  "name": "rpc",
  "kind": "builtin",
  "state": "running",
  "ram": 2048,
  "refs": 0,
  "version": "1.0.0",
  "manifest": {
    "kind": "builtin",
    "abi": 1,
    "title": "RPC Console"
  }
}
```

Если апплет поддерживает конфигурацию, ответ дополнительно содержит `config`. Для фабрики без созданного экземпляра возвращаются `state: "missing"`, `ram: 0`, `refs: 0` и минимальный builtin-манифест.

### 5.4. `create` и `destroy`

```json
{ "id": "4", "method": "applet", "params": { "action": "create", "name": "led" } }
{ "id": "5", "method": "applet", "params": { "action": "destroy", "name": "led" } }
```

* `create` создаёт экземпляр из фабрики прошивки.
* Повторный `create` возвращает `409 already exists`.
* Неизвестная или не включённая в сборку фабрика возвращает `404 unknown builtin`.
* `destroy` разрешён только для остановленного builtin-экземпляра.
* Активный транспорт уничтожить нельзя.
* `destroy` удаляет экземпляр runtime, но не код из прошивки и не файлы SPIFFS.

### 5.5. `start`, `stop`

```json
{ "id": "6", "method": "applet", "params": { "action": "start", "name": "led" } }
{ "id": "7", "method": "applet", "params": { "action": "stop", "name": "led" } }
```

* `start` запускает созданный экземпляр и добавляет обычный апплет в локальный автозапуск.
* `stop` останавливает апплет и удаляет его из локального автозапуска.
* Действия `restart` нет — лишняя операция при наличии `create`/`destroy`/`start`/`stop`.
* При `refs > 0` остановка возвращает `409 refs > 0`.
* Ошибка выделения памяти при запуске возвращает `409 out of memory`.
* Для `mqtt` и `coap` эти действия возвращают `409 use transport.set`.
* Для `iot` (`Role::Core`) `stop`/`destroy` возвращают `409 always on`; NTP/логи/метрики гасятся через `config-set`.
* Остановка `rpc` делает последующие `cmd` и `install-*` недоступными до нового запуска `rpc`.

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

Конфиг апплета `iot` (пример):

```json
{
  "ntpEnabled": true,
  "logsEnabled": true,
  "logLevel": "info",
  "metricsEnabled": true,
  "metricsPeriodS": 10
}
```

| Ключ | Тип | Смысл |
|---|---|---|
| `ntpEnabled` | boolean | Запрос NTP при connect и периодический resync |
| `logsEnabled` | boolean | Upload логов на платформу (консоль UART не отключается) |
| `logLevel` | enum | `error` \| `warn` \| `info` \| `debug` \| `verbose` — порог upload |
| `metricsEnabled` | boolean | Сбор и publish системных метрик в telemetry |
| `metricsPeriodS` | number | Период метрик, секунды (1…3600) |

Отдельного апплета `metrics` нет — это часть `iot`. Остановка `iot` паузит NTP, logs upload и metrics; транспорт `mqtt`/`coap` и RPC остаются.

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
    "reply": "!OK iot=running,ota=running,coap=running,rpc=running\n"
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
| `400` | `invalid name`, `bad value`, `unknown property`, `bad line` | Неверные параметры |
| `404` | `unknown builtin`, `not installed`, `unknown action`, `mqtt not built` | Объект, фабрика или действие отсутствуют |
| `408` | timeout | Платформа не получила ответ вовремя |
| `409` | `already exists`, `refs > 0`, `out of memory`, `use transport.set`, `transport applet`, `always on` | Конфликт состояния |
| `422` | `chunk crc mismatch`, `file crc mismatch`, `size mismatch` | Повреждение или неполнота передаваемых данных |
| `500` | `config write failed`, `write_begin failed`, `write_chunk failed`, `write_end failed` | Ошибка устройства или SPIFFS |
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

* `Running: N / Total`;
* `Applets RAM: X KB`;
* активный транспорт;
* доступные транспорты;
* предупреждение о возможном offline до 30 с при переключении.

Таблица:

| Колонка | Источник |
|---|---|
| Name | `list.name` |
| Kind | `list.kind`, всегда `builtin` |
| Version | `list.version` |
| State | `list.state` |
| RAM | `list.ram` |
| Refs | `list.refs` |
| Actions | Доступные lifecycle-операции |

Кнопки:

* `Create` — для `missing`;
* `Start` — для `stopped`;
* `Stop` — для `running`, кроме транспортов;
* `Destroy` — для остановленного экземпляра;
* `Switch transport` — для неактивного `mqtt` или `coap`;
* `Stop` отключена при `refs > 0`.

UI не показывает редактор исходного кода, выбор языка, установку по URL или поля подписи.

### 10.2. Детали

По клику UI вызывает `applet/info` и показывает:

* имя, builtin kind, версию и состояние;
* RAM и refs;
* поля манифеста, которые реально вернула прошивка;
* форму config только при непустом `manifest.properties`.

### 10.3. Console

Console доступна при feature `cmd`.

* UI отправляет одну команду через RPC `cmd`.
* Подсказки содержат только команды, разрешённые §7.
* UI не предлагает `REBOOT`, `PUT`, `D`, `END`, `ABORT`.
* Для перезагрузки используется отдельное действие `reboot`.
* Для файловой передачи используется отдельный workflow `applet/install-*` с прогрессом `seq / total`.

### 10.4. Offline

В offline-режиме UI показывает последние `reported.apps` и `reported.transport` read-only. Все RPC-действия недоступны.

---

## 11. Приёмка

1. Устройство публикует только применимые features из набора `applets`, `transport-mqtt`, `transport-coap`, `uart`, `cmd`.
2. Устаревшие атрибуты загружаемых апплетов, языков и подписей отсутствуют.
3. `applet/list`, `status`, `info` возвращают согласованные состояния builtin-апплетов.
4. `create`, `destroy`, `start`, `stop` соблюдают ограничения состояния и refs.
5. `transport.set` пишет NVS и reboot; после boot активен только выбранный транспорт.
6. После переключения на CoAP устройство восстанавливает Observe-подписки.
7. Три пропущенных heartbeat переводят CoAP-устройство в offline.
8. RPC работает поверх MQTT и CoAP с одинаковым конвертом.
9. UART и `cmd` возвращают одинаковый результат для разрешённых не потоковых команд.
10. `cmd` отклоняет `REBOOT`, `PUT`, `D`, `END`, `ABORT`.
11. `cmd` и `install-*` возвращают `503`, если `rpc` не запущен.
12. `install-*` передаёт файл чанками до 192 байт и проверяет CRC-32 чанков и файла.
13. `install-*` не создаёт исполняемый апплет и не меняет lifecycle builtin-апплетов.
14. `!LS flash` и `!RM flash` работают только с SPIFFS `/storage`.
15. Раздел `storage` не помечен как flash-encrypted.
16. Ротация device token отклоняет старую DTLS-PSK-сессию.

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
