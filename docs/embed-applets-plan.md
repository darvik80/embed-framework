# План: applets, CoAP и безопасная загрузка (embed-framework, ESP32-S3)

Статус: план, код не начат. Контракт с платформой: `docs/iot-platform-embed-applets-spec.md`.

## 1. Решения (подтверждены)

| Тема | Решение |
|---|---|
| CoAP | Полный транспорт: DTLS-PSK, POST uplink, Observe downlink, Block-wise, ping, heartbeat presence |
| Скрипты | Lua первым. WASM и Python — позже, по необходимости |
| Безопасность | Secure Boot v2 и flash encryption обязательны |
| Модель | Два вида: `builtin` (вшит в прошивку, create/destroy по RPC) и `script` (Lua из SPIFFS, подписан) |
| Хранилище | SPIFFS `storage` без изменений |
| Установка апплетов | По URL через `esp_http_client`, SHA-256 и ECDSA P-256 |
| Платформа | Работает только по ТЗ, код прошивки для неё не нужен |

Решено: CoAP и MQTT самоисключающие, одновременно один активный транспорт. Python не делаем. Консоль `cmd` не делаем.

## 2. Архитектура

```
app_main
 ├─ embed_core      WiFi, MQTT (как есть), NVS, factory reset, firmware_slot
 ├─ embed_coap      (новый) CoAP поверх UDP+DTLS-PSK, Observe, Block, ping
 ├─ embed_applet    (новый) runtime апплетов: builtin-фабрика, lifecycle, script-engine интерфейс
 ├─ embed_lua (новый) Lua 5.4 + биндинги embed.*
 └─ cogitor_iot     протокол Cogitor: транспорт-биндинг MQTT/CoAP, RPC-конверт,
                    RPC applet, каталог и проверка подписей, OTA, NTP, логи
```

**Слои (соблюдаем правило из прошлой итерации):** в `embed_*` нет бренда. Протокол Cogitor (mnemonics `v1/t`, `v1/o/upd` и т. д.) живёт только в `cogitor_iot`.

### 2.1. Два вида апплетов

| | builtin | script |
|---|---|---|
| Код | C++ в прошивке, фабрика по имени | Lua в `/storage/apps/<name>/` |
| Жизненный цикл | create, start, stop, restart, destroy | install, start, stop, restart, remove |
| Память | heap (`unique_ptr`), не в `EMBED_SERVICE_SIZE` | Lua state с лимитом, в PSRAM |
| Пример | `metrics`, `led`, `ota`, `coap`, `mqtt` | `thermo` |

Builtin-апплеты — это существующие сервисы, обёрнутые в интерфейс `embed::Applet` (`start`, `stop`, `state`, `ramBytes`, `properties`). Транспорты (`coap`, `mqtt`) — builtin с ролью `transport`.

> **Актуально с 1.3 (см. §16):** интерфейс — `embed::applet::Capability`, апплет — строка `CapabilityDef` в `CapabilityRegistry`; `start`/`stop` вызывают `enable()`/`disable()` сервиса. Отдельных `Applet`-классов и фабрик больше нет.

### 2.2. Транспорт как абстракция (главный рефакторинг)

Сейчас `IotService` напрямую использует `MqttService`. CoAP без этого не встанет.

Вводим в `cogitor_iot` интерфейс `IotTransport`:
* сообщение = `(channel, payload)`, где `channel` — короткая мнемоника (`v1/t`, `v1/r/req`, …);
* MQTT: `channel` → топик `v1/t` (как сейчас);
* CoAP: `channel` → путь `/v1/t` (POST) или Observe-ресурс.

Сигналы `connected`, `disconnected`, `message` единые. Регресс MQTT проверяем до начала CoAP.

## 3. Безопасность: Secure Boot v2 и flash encryption

Это первый шаг, потому что он меняет процесс прошивки. Делать после появления апплетов — дорого.

### 3.1. Что включаем
* Secure Boot v2 (подпись bootloader и app).
* Flash encryption в **development mode** для dev-устройств. Release mode — одноразовый (после прошивки нельзя перепрошить по UART). Переход на release — отдельное решение.
* NVS encryption для `fctry` (токен, пароль WiFi).
* SPIFFS `storage` с флагом `encrypted` в `partitions_ota.csv`.

Ключи (`CONFIG_SECURE_BOOT_V2_ENABLED`, `CONFIG_SECURE_FLASH_ENC_ENABLED`, `CONFIG_SECURE_FLASH_ENCRYPTION_MODE_DEVELOPMENT`, `CONFIG_NVS_ENCRYPTION`) — **проверить имена по документации ESP-IDF 5.5** перед применением.

### 3.1a. Решения по ключам (приняты)

| Вопрос | Решение |
|---|---|
| Кто владеет приватным ключом Secure Boot | Сторона проекта `embed-framework`. Платформа приватный ключ не получает. |
| Алгоритм | RSA-3072 (по умолчанию для Secure Boot v2 в IDF). Поддержку ECDSA на ESP32-S3 в IDF 5.5 проверить, но не обязательно переходить. |
| Сколько ключей прожигаем | **Два**: основной и резервный. Оба digest прожигаются разом. Потеря основного ключа не делает парк неподписываемым. |
| Где хранятся | Приватные ключи вне репозитория: зашифрованный архив или менеджер паролей плюс второй офлайн-носитель. В `.gitignore` добавить `*.pem` и `secure_boot_*`. |
| Flash encryption | Development mode на dev-устройствах. Release — отдельное решение позже. |

**Тестовая плата:** ESP32-S3 (QFN56, rev v0.2, PSRAM 8 MB), COM7 (CH340). Проверка read-only `get-security-info`: Secure Boot выключен, flash encryption выключена, `SPI_BOOT_CRYPT_CNT = 0`. eFuse чистые, можно начинать P0.

### 3.2. Подводные камни
1. **eFuse необратимы.** Ключ Secure Boot и флаги flash encryption прожигаются один раз. Ошибка в ключе = плата не загружается. Сначала — на отдельной тестовой плате.
2. **Потеря приватного ключа Secure Boot = потеря возможности обновить парк.** Ключ хранится вне репозитория (KMS или офлайн-носитель), с бэкапом.
3. **OTA-образы должны быть подписаны Secure Boot-ключом.** Bootloader откажется загружать неподписанный app. Подписывает **наша сборка**. Платформа хранит и раздаёт уже подписанный `.bin` и приватного ключа не видит. Нужно проверить, что текущий пайплайн OTA не пересобирает прошивку без подписи.
4. **Flash encryption и производительность.** Чтение кода из flash-кэша не меняется, но запись в зашифрованный раздел медленнее. Для `storage` это важно при установке апплетов.
5. **Отладка.** В release-режиме JTAG и UART download отключаются. В development — доступны. На dev-устройствах используем development.

### 3.3. Проверка
* Прошивка подписанным ключом загружается.
* Неподписанный образ отклоняется bootloader.
* OTA подписанным образом проходит end-to-end.
* Factory reset и импорт credentials работают с зашифрованным NVS.

## 4. CoAP (полный)

### 4.1. Библиотека
* **Спайк 1:** `libcoap` (BSD-2) с mbedtls DTLS-PSK на ESP32-S3. Проверить: доступность в component registry, сборку на IDF 5.5, RAM и flash при одновременной работе с WiFi.
* Если `libcoap` не подходит — писать минимальный CoAP сами. Это больше кода и больше ошибок. Blockwise (RFC 7959) и Observe (RFC 7641) писать самим долго.

### 4.2. Что должно работать
* DTLS 1.2 PSK: identity `{product}.{device}`, ключ — токен.
* POST uplink с `CON` и ожиданием `2.04`.
* GET + Observe на 7 ресурсов из spec §4.3. Переподписка после reboot и смены транспорта.
* Block1/Block2 для тел > 1 КБ.
* Ping (пустой CON) каждые ~45 с, чтобы держать NAT.
* Heartbeat `POST /v1/s` каждые 60 с (presence вместо LWT).
* Переподключение с exponential backoff (как в MQTT).

### 4.3. Подводные камни
* **DTLS handshake дорогой по RAM** и занимает время. Нужен замер до решения о поддержке CoAP и MQTT одновременно.
* **UDP и NAT.** Ping обязателен, иначе сессия теряется через ~минуту.
* **Нет LWT в CoAP.** Presence — heartbeat. Платформа получает offline через ~3 минуты. Это ожидаемо, не баг.
* **Observe после reboot.** Регистрацию Observe надо повторять. Иначе downlink молча не приходит.
* **Блочная передача нужна с первого дня.** Конфиги и манифесты > 1 КБ.

## 5. Lua-скрипты

### 5.1. Runtime
* **Спайк 2:** Lua 5.4 на ESP32-S3. Замер flash (код VM), RAM на state, время старта. Проверить порт и лицензию (Lua — MIT).
* Один Lua state на script-апплет. Лимит памяти через кастомный аллокатор `lua_newstate`. Лимит — из конфига, по умолчанию 64 КБ.
* Бюджет инструкций: `lua_sethook` с count-hook. Превышение → остановка скрипта, `failed`.
* Выполнение в собственной FreeRTOS-задаче апплета, **не** в `embed_evt`.

### 5.2. Биндинги (ABI v1)

```lua
embed.log(level, msg)
embed.publish_telemetry(key, value)        -- v1/t
embed.report_attr(key, value)              -- v1/a
embed.rpc_register(name, params, handler)  -- v1/r/req
embed.config()                             -- таблица из config-set
embed.every(ms, fn)                        -- таймер, без блокировки
embed.on_attr(key, fn)                     -- v1/a/upd
```

Биндинги не блокируют. `embed.sleep` запрещён. Ошибки в скрипте не роняют прошивку.

### 5.3. Подводные камни
* **Lua не потокобезопасна.** Все вызовы — из одной задачи апплета. Входящие сообщения ставятся в очередь.
* **Таймеры через `esp_timer`, не `vTaskDelay` в скрипте.**
* **Сбои скриптов.** Счётчик падений; после 3 подряд — `failed` и выход из автозапуска.
* **Версия ABI.** `abi` из манифеста сравнивается с прошивкой. Несовпадение → `422`/`400` при установке.

## 6. Установка апплетов (script)

1. `install` по URL (`esp_http_client`, TLS через уже подключённый CRT bundle).
2. Скачивание в `/storage/apps/.tmp-<name>` с `esp_http_client`, SHA-256 на лету (`embed/crypto.hpp`).
3. Проверка подписи ECDSA P-256 по `kid` из вшитого списка (mbedtls/PSA — **проверить доступность в IDF 5.5**).
4. Манифест: проверка `sha256` и подписи, парсинг, валидация полей.
5. `rename` в `/storage/apps/<name>/`. Старый артефакт остаётся до успеха.

**Подводные камни:**
* **Загрузка по HTTPS в `embed_evt` запрещена.** Задача установки отдельная (как `OtaService`).
* **Неатомарный rename на SPIFFS.** SPIFFS не даёт `rename` поверх существующего файла надёжно. Схема: записать `.new`, удалить старый, переименовать. Если прервалось между шагами — при старте восстанавливаем из `.new`. Проверить поведение SPIFFS на IDF 5.5.
* **Память при установке.** SHA-256 и ECDSA требуют RAM. Установка не запускается, если свободной внутренней RAM мало.
* **Лимит 64 КБ** на артефакт — из спеки, проверить на реальном Lua-скрипте.

## 7. RPC applet в прошивке

Реализация `cogitor_iot/applet_rpc.cpp`: все действия из spec §5 через `RpcRegistry`. Ответы в формате `{id, code, message, data}`.

* `transport.set` — ответ сразу, переключение через `embed::Signal` в отдельной задаче.
* `install` — возвращает `202` и `job`, задача ведёт `stage` и `progress`.
* `reported.apps` и `reported.transport` обновляются при изменении состояния.
* Автозапуск — NVS namespace `applets`.

## 8. Фазы

| Фаза | Что | Зависит от | Выход |
|---|---|---|---|
| **P0** | Secure Boot v2 + flash encryption (development) на тестовой плате, затем на dev-устройствах. OTA с подписью. | — | Прошивка загружается, OTA работает |
| **P1** | Спайки: libcoap+DTLS-PSK (RAM/flash), Lua 5.4 (RAM/flash), SPIFFS rename | — (параллельно с P0) | Цифры и решение по библиотекам |
| **P2** | `IotTransport`: MQTT через абстракцию, регресс | — | MQTT без изменений поведения |
| **P3** | `embed_coap`: полный CoAP | P1, P2 | CoAP-сессия с платформой |
| **P4** | `embed_applet` + builtin + RPC `applet` (list, info, status, create, destroy, start, stop, restart, transport.set) | P2 | Вкладка Applets работает на builtin |
| **P5** | `embed_lua`: runtime, биндинги, install, remove, config | P1, P4 | Script-апплет установлен по URL и работает |
| **P6** | Интеграция с платформой по ТЗ, приёмка §11 ТЗ | P3, P5, команда платформы | Приёмка |
| **P7** | WASM (опционально) | P5 | По необходимости |

P0 и P1 можно начинать сразу. P2 — после решения по P1.

## 9. Изменения в проекте

* `partitions_ota.csv`: добавить раздел `nvs_keys` (ключи NVS encryption для `fctry`) и флаг `encrypted` для `storage` (SPIFFS). Требуется перепрошивка по USB — dev-устройства, миграция не нужна.
* `sdkconfig.defaults`: секция Secure Boot и flash encryption (после проверки имён ключей).
* `main/main.cpp`: регистрация builtin-фабрики и `applet` RPC. Порядок в `app_main` не меняется: `checkCrashLoopRollback` остаётся раньше сервисов.
* Новые компоненты: `embed_coap`, `embed_applet`, `embed_lua`.
* `components/cogitor_iot/`: `IotTransport`, `applet_rpc`, `applet_catalog` (проверка подписей).
* `docs/`: этот план и ТЗ платформы; после реализации — обновить `embed-framework-manual.md` и `ota.md`.

## 10. Риски

| Риск | Вероятность | Меры |
|---|---|---|
| Потеря ключа Secure Boot | средняя | Хранение вне репозитория, бэкап, процедура ротации через `kid` |
| Неподписанный OTA после включения SB | высокая | Сборка подписывает образ до включения SB; платформа раздаёт уже подписанный бинарь |
| Нехватка RAM: TLS + DTLS + Lua | высокая | Один активный транспорт, замеры в P1, лимит Lua 64 КБ |
| SPIFFS rename при сбое | средняя | Схема `.new`, восстановление при старте, тест на отключение питания |
| libcoap не собирается на IDF 5.5 | средняя | Запасной вариант: свой минимальный CoAP, решение в P1 |
| Расхождение ТЗ платформы и прошивки | высокая | Приёмочные тесты по §11 ТЗ, общий набор JSON-примеров |

## 11. Решения

1. CoAP и MQTT самоисключающие. Отражено в ТЗ §4.6.
2. Ключи Secure Boot: §3.1a (два ключа RSA-3072, владелец — сторона проекта).
3. Builtin-апплеты первой очереди: `metrics`, `led`, `ota`, `coap`, `mqtt`.
4. Тестовая плата подключена (COM7), eFuse чистые. P0 можно начинать.

## 12. P0 выполнен на тестовой плате (COM7)

Плата: ESP32-S3 QFN56 rev v0.2, PSRAM 8 MB octal, flash 16 MB. Статус по шагам:

| Шаг | Статус | Что проверено |
|---|---|---|
| Сборка текущей прошивки | сделано | idf.py build без ошибок; ESP-IDF 5.5.1 в C:\esp\esp-idf-v5.5.1 |
| Октальная PSRAM | сделано | в логе Found 8MB PSRAM, memory test OK |
| Secure Boot v2 | сделано | Valid secure boot key blocks: 0 1, secure boot verification succeeded, подпись app RSA-PSS OK |
| Flash encryption (development) | сделано | Flash encryption completed, SPI_BOOT_CRYPT_CNT = 1, ключ XTS-AES-128 сгенерирован в чипе (BLOCK_KEY2) |
| NVS encryption | сделано | NVS Encryption - Registering Flash encryption-based scheme, fctry ready |

Итоговое состояние eFuse: SECURE_BOOT_DIGEST0 (BLOCK_KEY0, primary), SECURE_BOOT_DIGEST1 (BLOCK_KEY1, backup), SECURE_BOOT_KEY_REVOKE2 = 1, SECURE_BOOT_EN = 1, SPI_BOOT_CRYPT_CNT = 1, JTAG отключён навсегда. DIS_DOWNLOAD_* не прожигались, UART-прошивка работает (ROM в режиме Secure Download, eFuse через espefuse больше не читаются).

### 12.1. Ключи и подпись (вне репозитория)

* Ключи: %USERPROFILE%\.embed-secure-boot\sb_key_primary.pem и sb_key_backup.pem (RSA-3072). Backup-ключ нужно хранить отдельно от рабочей машины. Потеря обоих ключей означает невозможность обновить прошивку.
* Подпись: IDF не подписывает автоматически, пока CONFIG_SECURE_BOOT_BUILD_SIGNED_BINARIES выключен. Команды подписи:

`
espsecure.py sign_data -k <primary.pem> -v 2 -o build/signed/bootloader-signed.bin build/bootloader/bootloader.bin
espsecure.py sign_data -k <backup.pem>  -v 2 --append_signatures -o <тот же файл> <тот же файл>   (через .tmp, так как вход и выход не могут совпадать)
espsecure.py sign_data -k <primary.pem> -v 2 -o build/signed/embed-framework-signed.bin build/embed-framework.bin
espsecure.py verify_signature -v 2 -k <key.pem> <файл>   # ожидается "verification successful"
`

* Таблица разделов (partition-table.bin) и ota_data_initial.bin не подписываются.

### 12.2. Изменения, которые пришлось сделать по ходу

* partitions_ota.csv: таблица переехала на 0x10000 (bootloader с Secure Boot ~0x9000 байт не помещается при 0x8000). nvs → 0x11000, phy_init → 0x17000, otadata → 0x18000. Разделы app и storage/fctry на своих местах. Все dev-устройства требуют полной перепрошивки по USB (OTA старой раскладки не совместима).
* Флаг encrypted стоит на otadata, storage. На nvs и fctry флаг **не ставить**: IDF возвращает ESP_ERR_NVS_WRONG_ENCRYPTION. Их защищает NVS encryption.
* Добавлен nvs_key (nvs_keys, 0x800000, 0x1000): ключи NVS encryption. Требует 16 MB flash, поэтому sdkconfig.defaults переведён на CONFIG_ESPTOOLPY_FLASHSIZE_16MB.
* components/embed_core/src/nvs_store.cpp: при CONFIG_NVS_ENCRYPTION инициализация через nvs_flash_secure_init(_partition), ключи читаются из nvs_key или генерируются при первой загрузке. Без CONFIG_NVS_ENCRYPTION поведение прежнее.
* sdkconfig.defaults: CONFIG_PARTITION_TABLE_OFFSET=0x10000, 16 MB flash. Включения Secure Boot и FE, а также CONFIG_NVS_ENCRYPTION сейчас **только в локальном sdkconfig** (он в .gitignore), потому что они меняют поведение прошивки на плате необратимо. В sdkconfig.defaults их переносить после решения по процедуре для команды.

### 12.3. Ограничения, которые нужно знать

* Secure Download Mode: espefuse не читает eFuse, erase_region и запись больших диапазонов (выше ~0x1A0000) не работают. Запись возможна только с `--encrypt`. Раздел `nvs` стирается через `erase_region 0x11000 0x6000` (работает). Для `fctry` и `nvs_key` 0xFF записан через `--force`: это единственное исключение из стандартной защиты esptool.
* FE в dev-режиме: idf.py flash с включённым Secure Boot прошивает неподписанный app и не прошьёт bootloader. Прошивка только подписанными образами через `esptool write_flash --encrypt`.
* Wi-Fi пароль и токен Cogitor не коммитятся: лежат в локальном `sdkconfig` (gitignored), в `sdkconfig.defaults` остаются только безопасные значения.
* **ESP32-S3 работает только в диапазоне 2.4 GHz.** Сеть `D15-03` на 5 GHz не подходит, для платы используется 2.4 GHz-радио той же сети.
* Wi-Fi-настройки лежат в `fctry` (0x7FC000), который esptool в Secure Download Mode не стирает. Менять их через портал: burst-сброс (три RST за 10 с), затем импорт JSON или `/save`.
* CA платформы (`https://iot.cogitor.dev/api/v1/mqtt/ca.pem`) вложен в прошивку как `components/cogitor_iot/certs/cogitor_ca.pem` и возвращается через `CogitorCredentials::cert()`. Текущий CA: `CN=Cogitor IoT CA 2026-12-04`, для `mqtts://` используется только он, CRT-бандл для MQTT не нужен.

### 12.4. Итог P0

* P0 закрыт. Плата `esp32-s3-test` (product `Main`) подключена к `iot-mqtt.cogitor.dev:8883` по TLS и `online` на платформе (`mqtt_session` tls, `fw_version` 1.1.0).
* Проблемы платформы, которые блокировали подключение, закрыты: CA перевыпущен, сертификат брокера на `CN=iot-mqtt.cogitor.dev`, клиентский сертификат больше не требуется.
* Dev-флаг пропуска проверки имени удалён, в коде его нет.

### 12.5. Следующий шаг

* P1 выполнен (см. §13). Следующий шаг: P2 (абстракция `IotTransport`, регресс MQTT).
* Остаток P1, который переносим в P3: замер RAM на одну DTLS-сессию реальным клиентом.

## 13. P1 спайки: результаты

Спайк вне репозитория: `D:\Projects\cpp\embed-spikes\p1-coap` (IDF 5.5.1, ESP32-S3 с PSRAM oct). Исходники: libcoap 4.3.5 (`obgm/libcoap`, ветка main), Lua 5.4.9 (`lua/lua`, тег v5.4.9).

| Компонент | Flash | Статическая RAM (.data+.bss) | Runtime heap (на плате) |
|---|---|---|---|
| libcoap: ядро + mbedTLS-бэкенд, BSD-сокеты поверх lwIP | ~72 КБ | ~12.4 КБ | контекст + DTLS-PSK эндпоинт (UDP 5684): 1.4 КБ |
| Lua 5.4.9 (стандартные библиотеки) | ~107 КБ | — | VM + openlibs: 16.7 КБ; скрипт 200 итераций: +5.4 КБ разово; после `lua_close` утечки нет |

Итоговый образ спайка: 769 КБ (вместе с IDF, lwIP, mbedTLS). Прошивка основного приложения ~1.5 МБ при слоте 2.5 МБ.

**Не измерено:** RAM на одну DTLS-сессию (реальный handshake клиента). Перенесено в P3.

**Рычаг памяти на сессию:** `CONFIG_MBEDTLS_SSL_IN_CONTENT_LEN` по умолчанию 16384 (OUT 4096). Для CoAP (сообщения в пределах MTU) достаточно порядка 2048. Предлагается выставить в `sdkconfig.defaults` и проверить на handshake в P3.

**Подводные камни, найденные на спайке:**
* Бэкенд `coap_io_lwip` libcoap требует пулы lwIP `MEMP_COAP_*`, которых нет в штатном lwIP ESP-IDF. Берём путь POSIX/BSD-сокетов с `ESPIDF_VERSION` (upstream ESP-IDF ветка: мультикаст через `netif_find`, без `ioctl`).
* `HAVE_MALLOC` обязателен, иначе `coap_malloc_type` не линкуется.
* `CONFIG_LWIP_IPV6=y` нужен для `sockaddr_in6`; сам IPv6 в libcoap выключен (`COAP_IPV6_SUPPORT 0`). `IPV6_RECVPKTINFO` и `gai_strerror` в lwIP отсутствуют, добавлены шимы в `coap_config.h`.
* Без `esp_netif_init()` и event loop любой сокетный вызов падает в `assert: tcpip_send_msg_wait_sem (Invalid mbox)`.
* `setsockopt IP_PKTINFO: Protocol not available`: не фатально, но ответы идут без явного адреса отправителя. Для одного интерфейса достаточно; проверить при нескольких интерфейсах.

**Решения:**
* DTLS-PSK в libcoap + mbedTLS на S3 работает. Эндпоинт поднимается, io-цикл отрабатывает.
* Lua 5.4.9 принимаем по RAM (VM ~17 КБ) и flash (~107 КБ). Версия `espressif/lua` (5.5.1) не используется, потому что по плану Lua 5.4.
* libcoap в реестре компонентов Espressif не найден: используем вендорные исходники через CMake-компонент.
* SPIFFS: отдельного спайка не делали, пользователь подтвердил SPIFFS ранее.

Плата после спайка вернулась на основную прошивку (подписана, encrypted), MQTT TLS снова `online`.
## 14. P2 и P3: статус

**P2: абстракция `IotTransport` (выполнено, регрессия MQTT зелёная).**
* `cogitor_iot/iot_transport.hpp`: интерфейс `IotTransport` (`start/stop/send`, сигналы `onConnected/onDisconnected/onMessage`), enum `Channel` и `channelPath()`.
* `MqttTransport` (`mqtt_transport.hpp/.cpp`) реализует интерфейс поверх `embed::MqttService`. Поведение MQTT не менялось.
* `IotService` принимает `std::unique_ptr<IotTransport>`. Сервисы NTP, DeviceInfo и OTA подписываются на `IotConnected`.

**P3: CoAP over DTLS-PSK (выполнено на проде, `Main/esp32-s3-coap`).**
* Клиент: `components/embed_coap` (`embed::coap::Client`) поверх вендорного libcoap 4.3.5 (`third_party/libcoap`).
* Транспорт: `CoapTransport` (`cogitor_iot/coap_transport.hpp`), выбирается `CONFIG_EMBED_COGITOR_IOT_TRANSPORT_COAP`.
* Проверено: DTLS-PSK handshake, `CoAP session up`, Observe-подписки, телеметрия через CoAP, 150 с без перезагрузок.
* Для работы на платформе нужен `dtls_psk_enabled` у устройства (включается на стороне платформы).

**Правки в вендорном libcoap (`third_party/libcoap`, отличаются от upstream 4.3.5):**
* `coap_mbedtls.c`: в путях чтения/отправки после handshake добавлен эмит `COAP_EVENT_DTLS_CONNECTED` (иначе клиент не видит подключение).
* `coap_mutex_internal.h`: ветка `ESP_PLATFORM` с FreeRTOS recursive mutex (вместо заглушки). Используется только при `COAP_THREAD_SAFE=1`.

**Конфигурация, без которой не работает:**
* `CONFIG_MBEDTLS_SSL_PROTO_DTLS`, `CONFIG_MBEDTLS_PSK_MODES`, `CONFIG_MBEDTLS_KEY_EXCHANGE_PSK` (в `sdkconfig.defaults`).
* `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=8192`: Observe-уведомления идут через default event loop, при 3 КБ задача `sys_evt` переполнялась.
* `httpd` портала: стек 12 КБ, буферы импорта/экспорта в куче (иначе переполнение стека HTTP-задачи).

**Известные ограничения:**
* EN/RST-бёрст (`CX-005`) считает `POWERON`, `EXT` и `USB`; три сброса в пределах 10 с сбрасывают идентичность и Wi‑Fi. `PANIC` и `INT_WDT` не считаются. При ручной отладке с частыми ресетами это срабатывает.
* Записи логов до синхронизации времени (SNTP) не публикуются: `gettimeofday()` даёт 1970 год.

**Следующее:** фазы из §8 (апплеты, Lua §5). Коммит не делался.

## 15. P4 / P5 / P6: статус (ветка `feat/applets-1.2.0`, fw 1.2.0)

**P4 — `embed_applet` + builtin + RPC `applet` (выполнено).**
* Компонент `components/embed_applet`: `Applet` / `Factory` / `Runtime`, SPIFFS mount `/storage`, NVS autostart ns `applets`.
* Builtin-фабрики: `metrics`, `ota`, `mqtt`, `coap`, опционально `led`.
* `cogitor_iot/applet_rpc.cpp`: method `applet` — list/info/status/create/destroy/start/stop/restart/transport.set/config-*.
* `DeviceInfo` публикует `features` (`applets`, `transport-mqtt`, `transport-coap`), `apps`, `transport`.

**P5 — `embed_lua` (выполнено, базовый runtime).**
* Vendored Lua 5.4.9 в `third_party/lua54` (без `liolib`/`loslib`/`loadlib`); runtime — `components/embed_lua`.
* `LuaApplet`: свой FreeRTOS task, лимит аллокатора 64 КБ, count-hook, `embed.*` ABI v1 (log, publish_telemetry, report_attr, config, every, on_attr, rpc_register stub).
* `install` / `install-status` / `install-abort` / `remove`: HTTPS download, SHA-256 always; ECDSA optional (`CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE`, default n until platform keys).

**P6 — интеграция (device-side done; platform Applets UI — по ТЗ на стороне платформы).**
* Версия `version.txt` = `1.2.0`.
* Вкладка Applets на платформе появится, когда `reported.features` содержит `applets` и платформа закроет свой кусок ТЗ.
* `transport.set` пишет NVS и через ~400 мс переключает, если оба транспорта в образе; иначе reboot с предпочтением из NVS (сейчас в образе один транспорт по Kconfig).

**Известные ограничения 1.2.0:**
* ECDSA verify выключен по умолчанию.
* `embed.rpc_register` / `on_attr` — stub (принять вызов, без маршрутизации в `RpcRegistry`).
* Builtin start/stop не останавливает нижележащие `Service` (lifecycle-флаги applet runtime).
* CoAP Observe на проде: сессия держит только `/v1/a/upd` и `/v1/o/upd`. `/v1/r/req` не появляется в observers → RPC `applet` по CoAP таймаутится (408). Нужна доработка платформы (Observe на `r/req`) или проверка RPC на MQTT-устройстве. Observe на клиенте разведены по 500 мс, `r/req` первым.
* Приёмка §11 ТЗ с UI платформы — отдельный шаг команды платформы.

## 16. 1.3: минимальный контракт (выполнено)

* Апплет = строка `CapabilityDef` (name/role/version/deps/manifest/RAM hint/backend) в `CapabilityRegistry`; JSON `list`/`status`/`reported.apps` и `refs` вычисляются из каталога на лету.
* Backend: `Service` (`Capability::state/enable/disable/configJson/setConfig` на сервисе), `Console` (флаги `ConsoleService`), `Transport` (`TransportManager::started()` + активное имя).
* `runtime.cpp` — единственное место, где строка каталога превращается в вызов бэкенда; NVS-политика `autostart`/`transport` — там же.
* Удалены `uart_applet`, `rpc_applet`, `garland_applet`, `iot_applet` и интерфейс `Applet`; `ConsoleService` стал обычным `embed::Service`, создаётся в `main`.
* Hard-dep при `start` должен уже работать (`409 dependency not running`); первый проход bootstrap поднимает апплеты без deps.
* Wire-контракт не менялся: `enabled`/`disabled`/`failed`, `refs` из запущенных зависимых.
