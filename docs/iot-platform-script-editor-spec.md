# Спецификация: редактор script-апплетов (вебморда)

Статус: **контракт устройства 1.2.0** (embed-framework).  
Связанный документ: [iot-platform-embed-applets-spec.md](./iot-platform-embed-applets-spec.md) (§3 features, §5.10 RPC, §7 манифест).

## 1. Цель

Пользователь в UI IoT Platform открывает script-апплет, правит исходник (Lua или WASM) и сохраняет обратно на устройство **без обязательного CDN**, через RPC `applet`.

| Актёр | Делает |
|---|---|
| Устройство | Репортит capability; отдаёт/принимает исходник чанками |
| Вебморда | Редактор; сборка/разборка чанков; SHA-256; stop→save→start |
| Каталог / CDN | Опционально (`install` по URL) — вне этой фичи |

## 2. Feature detection

### 2.1. Reported attributes

```json
{
  "features": [
    "applets",
    "script",
    "lang:lua",
    "lang:wasm",
    "transport-mqtt",
    "transport-coap"
  ],
  "script": {
    "langs": ["lua", "wasm"],
    "editable": true
  }
}
```

| Ключ | Правило для UI |
|---|---|
| `"applets"` ∈ `features` | Вкладка Applets |
| `"script"` ∈ `features` | Кнопка **Edit script** / New script |
| `"lang:lua"` | В селекторе языка доступен Lua |
| `"lang:wasm"` | В селекторе языка доступен WASM |
| `reported.script.langs` | То же, удобный массив (источник истины рядом с features) |
| `reported.script.editable === true` | Разрешены `source-*` и inline save |

Если `"script"` нет — редактор скрыт (даже при наличии `lang:*`).  
Если `editable !== true` — только просмотр / install по URL (если платформа умеет).

Менюconfig устройства: `CONFIG_EMBED_APPLET_LUA` / `CONFIG_EMBED_APPLET_WASM`. Выключенный язык **не** появляется в `features` / `script.langs`.

### 2.2. Что не редактируется

| Имя / kind | UI |
|---|---|
| `kind: builtin` (`mqtt`, `coap`, `metrics`, `ota`, `led`, `lua`, `wasm`, …) | Нет Edit script |
| Engine markers `lua` / `wasm` | Только индикатор capability |
| `kind: script` | Edit / New |

## 3. UX вебморды

### 3.1. Open (выгрузка)

1. Устройство online; `"script"` в features.
2. Пользователь: script row → **Edit**.
3. UI: `source-get` с `offset=0`, затем пока `eof != true`.
4. Собрать decoded bytes → для `lang=lua` показать текст (UTF-8); для `lang=wasm` — hex/download или read-only binary viewer (v1: достаточно download + replace file).
5. Показать `manifest` с первого чанка (если есть).

### 3.2. New script

1. Имя: `[a-z0-9_-]{1,15}`, не занято builtin.
2. Язык ∈ `script.langs`.
3. Пустой шаблон (Lua) или пустой/минимальный WASM.
4. Save идёт тем же `source-begin|chunk|commit` (файла ещё нет — это нормально).

### 3.3. Save (загрузка)

1. Если апплет `running` → UI предлагает **Stop** (`action: stop`), иначе устройство ответит `409`.
2. Посчитать `size` и `sha256` (hex lowercase, 64 символа) по **сырым байтам** артефакта.
3. `source-begin` → цикл `source-chunk` → `source-commit` (+ manifest JSON).
4. Опционально `start`.
5. Обновить list / reported.apps.

### 3.4. Offline

Все `source-*` недоступны. Редактор read-only или disabled с текстом last seen.

## 4. RPC-контракт

Метод: `applet`. Все вызовы — `params.action`.

Лимит: MQTT `params` / inbound payload ≈ **1.2–1.4 КБ**. Поэтому тело только **чанками**.

Константа устройства: **max decoded chunk = 384 байта** (`kSourceChunkBytes`).  
Кодирование чанка: **base64** (стандартный alphabet, без переносов).

### 4.1. `source-get` — выгрузка

**Request**
```json
{
  "method": "applet",
  "params": {
    "action": "source-get",
    "name": "thermo",
    "offset": 0,
    "max": 384
  }
}
```

| Поле | Тип | По умолчанию | Описание |
|---|---|---|---|
| `name` | string | — | Имя script-апплета |
| `offset` | number | `0` | Байтовый offset в файле |
| `max` | number | `384` | Запрошенный размер чанка; устройство clamp ≤ 384 |

**Response `data`**
```json
{
  "name": "thermo",
  "lang": "lua",
  "encoding": "base64",
  "size": 1200,
  "sha256": "ab…64 hex",
  "offset": 0,
  "length": 384,
  "eof": false,
  "content": "<base64>",
  "manifest": { "name": "thermo", "lang": "lua", "version": "0.3.1", "kind": "script", "abi": 1 }
}
```

| Поле | Описание |
|---|---|
| `lang` | `"lua"` \| `"wasm"` (по `main.lua` / `main.wasm` на устройстве) |
| `size` | Полный размер файла, байт |
| `sha256` | SHA-256 всего файла |
| `length` | Число **decoded** байт в этом чанке |
| `eof` | `offset + length >= size` |
| `manifest` | Только при `offset == 0`, если файл есть |

Алгоритм UI: `buf += decode(content)`; `offset += length`; пока не `eof`.

### 4.2. `source-begin` — начать загрузку

```json
{
  "action": "source-begin",
  "name": "thermo",
  "lang": "lua",
  "size": 1200,
  "sha256": "ab…64 hex"
}
```

| Поле | Обязательно | Ограничения |
|---|---|---|
| `name` | да | valid name; не builtin |
| `lang` | да | есть в `lang:*` / `script.langs` |
| `size` | да | `1 … 65536` |
| `sha256` | да | 64 hex |

Успех: `code: 0`, `data: { "stage": "upload" }`.  
Одновременно одна upload-сессия на устройство (`503 applet runtime busy`).

### 4.3. `source-chunk`

```json
{
  "action": "source-chunk",
  "name": "thermo",
  "offset": 0,
  "data": "<base64 ≤384 decoded bytes>"
}
```

`offset` должен совпадать с уже принятым числом байт (строго по порядку).  
Ответ: `{ "offset", "received", "size" }`.

### 4.4. `source-commit`

```json
{
  "action": "source-commit",
  "name": "thermo",
  "manifest": {
    "name": "thermo",
    "title": "Thermo",
    "version": "0.3.2",
    "kind": "script",
    "lang": "lua",
    "abi": 1
  }
}
```

`manifest` — object или JSON-string; опционален, но UI должен слать.  
Устройство: проверка sha256 всего upload → `main.lua` или `main.wasm` → optional `manifest.json` → adopt.  
При смене `lang` удаляется артефакт другого языка.

### 4.5. `source-abort`

```json
{ "action": "source-abort", "name": "thermo" }
```

Сброс незавершённой сессии и tmp-файла.

## 5. Ошибки (редактор)

| Code | message | Когда | UI |
|---|---|---|---|
| `0` | `ok` | Успех | — |
| `400` | `invalid name` / `bad value` | Имя/offset/lang/base64 | Показать поле |
| `404` | `not installed` | Нет файла / чужая сессия | Refresh list |
| `404` | `scripts not built` | Нет LUA и WASM в прошивке | Скрыть editor |
| `409` | `stop applet before install` | Running при begin | Stop → retry |
| `409` | `cannot install builtin` | Имя engine/builtin | Запретить |
| `422` | `sha256 mismatch` | Commit | Не retry без пересчёта |
| `400` | `size mismatch` | received ≠ size | Abort → begin |
| `500` | `storage write failed` | SPIFFS | Retry / storage |
| `503` | `applet runtime busy` | Другой upload/install | Подождать |

## 6. Манифест (кратко)

Обязательные поля при commit (см. полный §7 applets-spec):

| Поле | Значение |
|---|---|
| `name` | = имя установки |
| `title` | строка для UI |
| `version` | semver |
| `kind` | `"script"` |
| `lang` | `"lua"` \| `"wasm"` |
| `abi` | `1` |

Артефакт на устройстве: `/storage/apps/<name>/main.lua` или `main.wasm`, ≤ **64 КБ**.

## 7. Sequence

```text
UI                         Device
 |--- applet stop ---------->|
 |<-- ok --------------------|
 |--- source-get offset=0 -->|
 |<-- chunk + manifest ------|
 |--- source-get … --------->|  (until eof)
 |  [user edits]
 |--- source-begin --------->|
 |--- source-chunk × N ----->|
 |--- source-commit -------->|
 |<-- done ------------------|
 |--- applet start --------->|
```

## 8. Acceptance (платформа)

1. Устройство с `features` ⊇ `script` + `lang:lua` → кнопка Edit видна; без `script` — нет.
2. Open существующего Lua: полный текст совпадает с файлом на устройстве (sha256).
3. Save изменённого Lua → list показывает новый `version` из манифеста; `start` выполняет новый код.
4. Running script: Save предлагает Stop; без Stop → `409`.
5. WASM: Open отдаёт binary (base64); Save заливает новый `.wasm` при `lang:wasm` в features.
6. Offline: Edit disabled.
7. Чанки ровно по порядку; пропуск offset → `400`.
8. Неверный sha256 на commit → `422`, старый артефакт не повреждён (сессия сброшена после mismatch — UI должен begin заново).

## 9. Вне scope v1

* Live preview / REPL.
* Diff / blame.
* Подпись ECDSA на `source-commit` (пока `REQUIRE_SIGNATURE` только для URL-`install`).
* Редактирование builtin C++.
* Одновременный edit с двух клиентов (last-write-wins; одна upload-сессия).
