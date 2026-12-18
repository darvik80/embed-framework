#include "embed_core/device_settings.hpp"
#include "embed_core/nvs_store.hpp"
#include "embed/heap.hpp"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

namespace embed {

static const char* TAG = "dev.cfg";

namespace {

constexpr char kWifiNs[] = "wifi";
constexpr char kWifiBakNs[] = "wifi_b";
constexpr char kEmbedNs[] = "embed";
constexpr char kPortalKey[] = "portal";

FactoryResetHandler s_factoryResetHandler = nullptr;

esp_err_t eraseNamespace(const char* ns)
{
    NvsStore store;
    esp_err_t err = store.open(ns);
    if (err != ESP_OK) {
        return err;
    }
    err = store.eraseAll();
    if (err == ESP_OK) {
        err = store.commit();
    }
    return err;
}

void rebootTask(void* arg)
{
    const auto delayMs = reinterpret_cast<uintptr_t>(arg);
    if (delayMs > 0) {
        vTaskDelay(pdMS_TO_TICKS(delayMs));
    }
    ESP_LOGW(TAG, "Rebooting now");
    esp_restart();
}

bool loadWifiFrom(const char* ns, WifiSettings& out)
{
    out = {};
    NvsStore store;
    if (store.open(ns) != ESP_OK) {
        return false;
    }
    const bool have = store.getString("ssid", out.ssid.data(), out.ssid.size()) && out.ssid[0];
    store.getString("pass", out.password.data(), out.password.size());
    return have;
}

esp_err_t saveWifiTo(const char* ns, const WifiSettings& in)
{
    NvsStore store;
    esp_err_t err = store.open(ns);
    if (err != ESP_OK) {
        return err;
    }
    err = store.setString("ssid", in.ssid.data());
    if (err == ESP_OK) {
        err = store.setString("pass", in.password.data());
    }
    if (err == ESP_OK) {
        err = store.commit();
    }
    return err;
}

} // namespace

bool loadWifiSettings(WifiSettings& out)
{
    return loadWifiFrom(kWifiNs, out);
}

esp_err_t saveWifiSettings(const WifiSettings& in)
{
    return saveWifiTo(kWifiNs, in);
}

bool wifiSettingsPresent()
{
    WifiSettings w{};
    return loadWifiSettings(w);
}

bool loadWifiBackup(WifiSettings& out)
{
    return loadWifiFrom(kWifiBakNs, out);
}

esp_err_t saveWifiBackup(const WifiSettings& in)
{
    return saveWifiTo(kWifiBakNs, in);
}

esp_err_t eraseWifiSettings()
{
    return eraseNamespace(kWifiNs);
}

esp_err_t backupWifiSettings()
{
    WifiSettings w{};
    if (!loadWifiSettings(w)) {
        return ESP_ERR_NOT_FOUND;
    }
    return saveWifiBackup(w);
}

bool isConfigPortalRequested()
{
    NvsStore store;
    if (store.open(kEmbedNs) != ESP_OK) {
        return false;
    }
    uint8_t flag = 0;
    return store.getU8(kPortalKey, flag) && flag != 0;
}

esp_err_t setConfigPortalRequested(bool on)
{
    NvsStore store;
    esp_err_t err = store.open(kEmbedNs);
    if (err != ESP_OK) {
        return err;
    }
    if (on) {
        err = store.setU8(kPortalKey, 1);
    } else {
        err = store.erase(kPortalKey);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    }
    if (err == ESP_OK) {
        err = store.commit();
    }
    return err;
}

bool needsConfigPortal()
{
    if (wifiSettingsPresent()) {
        return false;
    }
#ifdef CONFIG_EMBED_WIFI_SSID
    // Seeded builds (lab SSID in sdkconfig): do not trap SoftAP after
    // flash / EN-RST burst factory-reset — sticky portal flag would kill MQTT
    // until someone joins SoftAP (and switching host PC WiFi is forbidden).
    if (CONFIG_EMBED_WIFI_SSID[0] != '\0') {
        if (isConfigPortalRequested()) {
            ESP_LOGW(TAG, "portal flag cleared — Kconfig WiFi seed present");
            (void)setConfigPortalRequested(false);
        }
        return false;
    }
#endif
    if (isConfigPortalRequested()) {
        return true;
    }
    return true;
}

void setFactoryResetHandler(FactoryResetHandler handler)
{
    s_factoryResetHandler = handler;
}

esp_err_t factoryResetSettings()
{
    if (s_factoryResetHandler) {
        return s_factoryResetHandler();
    }
    ESP_LOGW(TAG, "factory reset WiFi settings");
    const esp_err_t bak = backupWifiSettings();
    if (bak != ESP_OK && bak != ESP_ERR_NOT_FOUND) {
        ESP_LOGW(TAG, "backup before reset failed: %s", esp_err_to_name(bak));
    }
    eraseWifiSettings();
    return setConfigPortalRequested(true);
}

esp_err_t requestConfigPortal()
{
    ESP_LOGW(TAG, "config portal requested (keep creds)");
    return setConfigPortalRequested(true);
}

#if defined(CONFIG_EMBED_CONFIG_RESET_GPIO)
static constexpr int kResetGpio = CONFIG_EMBED_CONFIG_RESET_GPIO;
#else
static constexpr int kResetGpio = 0;
#endif

#if defined(CONFIG_EMBED_CONFIG_RESET_HOLD_MS)
static constexpr int kHoldMs = CONFIG_EMBED_CONFIG_RESET_HOLD_MS;
#else
static constexpr int kHoldMs = 3000;
#endif

static bool resetGpioReady = false;

static bool initResetGpio()
{
    if (kResetGpio < 0) {
        return false;
    }
    if (resetGpioReady) {
        return true;
    }
    const gpio_num_t pin = static_cast<gpio_num_t>(kResetGpio);
    gpio_reset_pin(pin);
    gpio_config_t io{};
    io.pin_bit_mask = 1ULL << static_cast<unsigned>(kResetGpio);
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    if (gpio_config(&io) != ESP_OK) {
        ESP_LOGE(TAG, "reset GPIO %d config failed", kResetGpio);
        return false;
    }
    resetGpioReady = true;
    return true;
}

static bool resetGpioLow()
{
    return gpio_get_level(static_cast<gpio_num_t>(kResetGpio)) == 0;
}

bool factoryResetGpioHeld()
{
    if (!initResetGpio()) {
        return false;
    }
    ESP_LOGD(TAG, "reset gpio=%d lvl=%d hold=%dms",
             kResetGpio, resetGpioLow() ? 0 : 1, kHoldMs);
    if (!resetGpioLow()) {
        return false;
    }
    ESP_LOGW(TAG, "reset GPIO %d low — hold %d ms to confirm", kResetGpio, kHoldMs);
    const TickType_t t0 = xTaskGetTickCount();
    while ((xTaskGetTickCount() - t0) < pdMS_TO_TICKS(kHoldMs)) {
        if (!resetGpioLow()) {
            ESP_LOGI(TAG, "reset cancel");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    return resetGpioLow();
}

static bool s_gpioWatchExtStack = false;

static void gpioWatchTask(void* /*arg*/)
{
    ESP_LOGI(TAG, "BOOT gpio=%d hold=%dms -> factory reset",
             kResetGpio, kHoldMs);
    bool holding = false;
    TickType_t since = 0;
    for (;;) {
        if (resetGpioLow()) {
            if (!holding) {
                holding = true;
                since = xTaskGetTickCount();
                ESP_LOGW(TAG, "BOOT pressed — keep holding %d ms to wipe creds", kHoldMs);
            } else if ((xTaskGetTickCount() - since) >= pdMS_TO_TICKS(kHoldMs)) {
                ESP_LOGW(TAG, "BOOT held — factory reset + portal");
                if (factoryResetSettings() == ESP_OK) {
                    scheduleReboot(300);
                }
                embed::heap::deleteSelf(s_gpioWatchExtStack);
                return;
            }
        } else if (holding) {
            holding = false;
            ESP_LOGI(TAG, "BOOT cancel");
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void startFactoryResetGpioWatch()
{
    if (!initResetGpio()) {
        return;
    }
    static bool started = false;
    if (started) {
        return;
    }
    started = true;
    (void)embed::heap::createPreferPsram(
        gpioWatchTask, "rst_gpio", 4096, nullptr, 4, nullptr, &s_gpioWatchExtStack);
}

void scheduleReboot(uint32_t delayMs)
{
    // ESP_LOG + esp_restart need headroom; 2 KiB overflowed under flash-encrypt.
    // One-shot: ignore further scheduleReboot while a reboot task is already armed.
    // Task never returns (esp_restart) — no deleteSelf needed.
    static TaskHandle_t handle = nullptr;
    if (handle != nullptr) {
        ESP_LOGW(TAG, "reboot already scheduled — ignore delay=%lu",
                 static_cast<unsigned long>(delayMs));
        return;
    }
    bool ext = false;
    if (embed::heap::createPreferPsram(
            rebootTask, "reboot", 4096, reinterpret_cast<void*>(delayMs), 5,
            &handle, &ext) != pdPASS) {
        handle = nullptr;
        ESP_LOGE(TAG, "reboot task create failed");
    }
}

#if defined(CONFIG_EMBED_CONFIG_RST_BURST_COUNT)
static constexpr uint32_t kRstBurstNeed = CONFIG_EMBED_CONFIG_RST_BURST_COUNT;
#else
static constexpr uint32_t kRstBurstNeed = 3;
#endif

#if defined(CONFIG_EMBED_CONFIG_RST_BURST_CLEAR_MS)
static constexpr uint32_t kRstBurstClearMs = CONFIG_EMBED_CONFIG_RST_BURST_CLEAR_MS;
#else
static constexpr uint32_t kRstBurstClearMs = 10000;
#endif

static constexpr uint32_t kRstBurstMagic = 0x52535421;
static constexpr char kRstCountKey[] = "rstc";

struct RstBurst {
    uint32_t magic;
    uint32_t count;
};

RTC_NOINIT_ATTR static RstBurst s_rstBurst;
static esp_timer_handle_t s_rstClearTimer = nullptr;

static const char* resetReasonName(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "POWERON";
    case ESP_RST_EXT: return "EXT";
    case ESP_RST_SW: return "SW";
    case ESP_RST_PANIC: return "PANIC";
    case ESP_RST_INT_WDT: return "INT_WDT";
    case ESP_RST_TASK_WDT: return "TASK_WDT";
    case ESP_RST_WDT: return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_SDIO: return "SDIO";
    case ESP_RST_USB: return "USB";
    case ESP_RST_JTAG: return "JTAG";
    default: return "OTHER";
    }
}

static bool isUserRstButton(esp_reset_reason_t r)
{
    return r == ESP_RST_EXT || r == ESP_RST_USB || r == ESP_RST_POWERON;
}

static uint32_t loadNvsBurstCount()
{
    NvsStore store;
    if (store.open(kEmbedNs) != ESP_OK) {
        return 0;
    }
    uint8_t c = 0;
    return store.getU8(kRstCountKey, c) ? c : 0;
}

static void saveNvsBurstCount(uint32_t count)
{
    NvsStore store;
    if (store.open(kEmbedNs) != ESP_OK) {
        return;
    }
    if (count == 0) {
        if (store.erase(kRstCountKey) == ESP_ERR_NVS_NOT_FOUND) {
            return;
        }
    } else {
        const uint8_t c = count > 255 ? 255 : static_cast<uint8_t>(count);
        if (store.setU8(kRstCountKey, c) != ESP_OK) {
            return;
        }
    }
    store.commit();
}

static uint32_t readBurstCount()
{
    if (s_rstBurst.magic == kRstBurstMagic) {
        return s_rstBurst.count;
    }
    return loadNvsBurstCount();
}

static void writeBurstCount(uint32_t count)
{
    s_rstBurst.magic = kRstBurstMagic;
    s_rstBurst.count = count;
    saveNvsBurstCount(count);
}

static void rstBurstClearCb(void* /*arg*/)
{
    const uint32_t was = readBurstCount();
    if (was == 0) {
        return;
    }
    ESP_LOGD(TAG, "rst burst clear was=%lu",
             static_cast<unsigned long>(was));
    writeBurstCount(0);
}

bool checkRstBurstFactoryReset()
{
    if (kRstBurstNeed == 0) {
        return false;
    }

    const esp_reset_reason_t why = esp_reset_reason();
    uint32_t count = readBurstCount();

    if (isUserRstButton(why)) {
        if (count < 100) {
            ++count;
        }
        writeBurstCount(count);
    }

    ESP_LOGD(TAG, "reset=%s burst=%lu/%lu",
             resetReasonName(why),
             static_cast<unsigned long>(count),
             static_cast<unsigned long>(kRstBurstNeed));

    if (count >= kRstBurstNeed) {
        ESP_LOGW(TAG, "EN/RST x%lu — factory reset + portal",
                 static_cast<unsigned long>(count));
        writeBurstCount(0);
        return true;
    }

    if (count > 0) {
        if (!s_rstClearTimer) {
            const esp_timer_create_args_t args = {
                .callback = &rstBurstClearCb,
                .arg = nullptr,
                .dispatch_method = ESP_TIMER_TASK,
                .name = "rst_burst",
                .skip_unhandled_events = true
            };
            if (esp_timer_create(&args, &s_rstClearTimer) != ESP_OK) {
                ESP_LOGW(TAG, "EN/RST clear timer create failed");
                return false;
            }
        }
        esp_timer_stop(s_rstClearTimer);
        esp_timer_start_once(s_rstClearTimer,
                             static_cast<uint64_t>(kRstBurstClearMs) * 1000ULL);
        ESP_LOGD(TAG, "rst need +%lu in %lums",
                 static_cast<unsigned long>(kRstBurstNeed - count),
                 static_cast<unsigned long>(kRstBurstClearMs));
    }
    return false;
}

} // namespace embed
