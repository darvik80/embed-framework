# Прошивка ESP32-S3 (Secure Boot + Flash Encryption)

Плата в **Secure Download Mode**: обычный `idf.py flash` **не подходит**.
Нужна подпись RSA-PSS и запись с `--encrypt`.

## Что нужно

| Что | Где |
|-----|-----|
| ESP-IDF 5.5.x | `C:\esp\esp-idf-v5.5.1` (или `$env:IDF_PATH`) |
| Ключ подписи | `%USERPROFILE%\.embed-secure-boot\sb_key_primary.pem` |
| USB-UART | CH340 платы (часто `COM7`) |
| Свободный COM | Закрой Serial Monitor / CLion Monitor / другой `esptool` |

Текущий READY для BW16: ESP **GPIO10** → BW16 **PA26**.

## Быстро (рекомендуется)

```powershell
# из корня репо, после idf.py build
.\scripts\flash_secure.ps1
.\scripts\flash_secure.ps1 -Port COM10   # если другой порт
```

Скрипт: подписывает `build/embed-framework.bin` → `build/signed/…-signed.bin`,
пишет в `ota_0` по адресу `0x20000` с `--encrypt`, делает hard reset.

## Вручную (PowerShell)

```powershell
. C:\esp\esp-idf-v5.5.1\export.ps1

idf.py build

$py = "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe"
$espsecure = "$env:IDF_PATH\components\esptool_py\esptool\espsecure.py"
$esptool = "$env:IDF_PATH\components\esptool_py\esptool\esptool.py"
$key = "$env:USERPROFILE\.embed-secure-boot\sb_key_primary.pem"
$port = "COM7"

New-Item -ItemType Directory -Force -Path build\signed | Out-Null

& $py $espsecure sign_data -k $key -v 2 `
  -o build\signed\embed-framework-signed.bin build\embed-framework.bin

& $py $esptool --chip esp32s3 -p $port -b 115200 `
  --before default_reset --after hard_reset --no-stub `
  write_flash --flash_mode dio --flash_freq 80m --flash_size 16MB `
  --encrypt 0x20000 build\signed\embed-framework-signed.bin
```

Baud `115200` надёжнее под SDM, чем 460800.

## Если порт занят / не коннектится

1. Закрой **всех**, кто держит COM (CLion Serial Monitor, `idf.py monitor`, Putty).
2. `Access denied` → порт занят. `No serial data` → не тот COM или чип не в download.
3. Залипший download: отпусти **BOOT**, RST. Нужен download вручную: зажми **BOOT**, тапни **RST**, отпусти BOOT, сразу запускай flash.
4. Лог ROM `wait uart download(secure mode)` = нормальный download, не «сломанный secure boot».

## После прошивки

| Ситуация | Действие |
|----------|----------|
| Свежий wipe / `!RESTORE` в логе | UART: `!RESTORE` (вернуть wifi + cogitor из backup) |
| BW16 SPI | Провод READY: ESP **GPIO10** ↔ BW16 **PA26** (+ SPI 18/38/19/5) |
| Factory reset | Сейчас `CONFIG_EMBED_CONFIG_RESET_GPIO=-1` (выкл). Иначе BOOT/DTR → loop |

## Bootloader / partition table

Обычный app-update **не** трогает bootloader. Перепрошивка bootloader/PT — отдельно,
только подписанным bootloader и с пониманием SDM-ограничений (см. `docs/embed-applets-plan.md` §12).

## Чего не делать

- `idf.py flash` на этой плате (неподписанный app / без `--encrypt`)
- Писать plaintext bin без `--encrypt`
- Терять оба ключа `sb_key_*.pem` — UART-обновление станет невозможным
