#include "esp_crt_bundle.h"
#include "embed/embed.hpp"
#include "embed_core/wifi_service.hpp"
#include "embed_core/metrics_service.hpp"
#include "embed_mqtt/mqtt_credentials.hpp"
#include "embed_core/nvs_store.hpp"
#include "embed_core/device_settings.hpp"
#include "embed_core/firmware_slot.hpp"
#include "cogitor_iot/cogitor_iot.hpp"
#include "embed_applet/embed_applet.hpp"
#if EMBED_APPLET_HAS_MQTT
#include "embed_mqtt/mqtt_service.hpp"
#include "cogitor_iot/mqtt_transport.hpp"
#endif
#if EMBED_APPLET_HAS_COAP
#include "cogitor_iot/coap_transport.hpp"
#endif
#if EMBED_APPLET_HAS_LED
#include "embed_extra/led_strip_service.hpp"
#include "embed_extra/garland_service.hpp"
#include "embed_extra/led_applet.hpp"
#endif
#if EMBED_APPLET_HAS_LUA
#include "embed_lua/lua_service.hpp"
#include "embed_lua/lua_applet.hpp"
#endif

#include "esp_app_desc.h"
#include "esp_tls.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
#include "embed_core/wifi_bridge_service.hpp"
#endif
#if defined(CONFIG_EMBED_BLE_BACKEND_NETBRIDGE_SPI)
#include "embed_ble/ble_bridge_service.hpp"
#elif defined(CONFIG_EMBED_APPLET_BLE) && CONFIG_EMBED_APPLET_BLE
#include "embed_ble/ble_service.hpp"
#endif
#if EMBED_APPLET_HAS_HTTP
#include "http_demo_service.hpp"
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>

namespace {

constexpr char TAG[] = "main";

/// SoftAP portal recovery over UART (PC stays on home Wi‑Fi). Send `!RESTORE\n`.
bool tryPortalUartRestore(uint32_t waitMs)
{
    if (!cogitor::iot::deviceSettingsBackupPresent()) {
        ESP_LOGW(TAG, "portal: no backup");
        return false;
    }

    constexpr uart_port_t kPort = UART_NUM_0;
    const bool installed = uart_is_driver_installed(kPort);
    if (!installed) {
        if (uart_driver_install(kPort, 1024, 0, 0, nullptr, 0) != ESP_OK) {
            return false;
        }
    }

    ESP_LOGW(TAG, "portal: !RESTORE in %lums",
             static_cast<unsigned long>(waitMs));
    const char* prompt = "!RESTORE to recover wifi/cogitor backup\r\n";
    uart_write_bytes(kPort, prompt, std::strlen(prompt));

    char line[32]{};
    size_t len = 0;
    const int64_t deadline = esp_timer_get_time() + static_cast<int64_t>(waitMs) * 1000;
    bool ok = false;
    while (esp_timer_get_time() < deadline) {
        uint8_t ch = 0;
        const int n = uart_read_bytes(kPort, &ch, 1, pdMS_TO_TICKS(50));
        if (n <= 0) {
            continue;
        }
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            line[len] = '\0';
            for (size_t i = 0; i < len; ++i) {
                if (line[i] >= 'a' && line[i] <= 'z') {
                    line[i] = static_cast<char>(line[i] - 'a' + 'A');
                }
            }
            const char* cmd = (line[0] == '!') ? line + 1 : line;
            if (std::strcmp(cmd, "RESTORE") == 0) {
                ok = (cogitor::iot::restoreDeviceSettingsBackup() == ESP_OK);
                break;
            }
            len = 0;
            continue;
        }
        if (len + 1 < sizeof(line)) {
            line[len++] = static_cast<char>(ch);
        } else {
            len = 0;
        }
    }

    if (!installed && uart_is_driver_installed(kPort)) {
        uart_driver_delete(kPort);
    }
    if (ok) {
        ESP_LOGW(TAG, "backup ok -> reboot");
        esp_restart();
    }
    return false;
}

/// NVS applets/transport, else Kconfig default among transports compiled in.
void resolveTransportPref(char* out, size_t outLen, const cogitor::iot::CogitorCredentials& creds)
{
#if EMBED_APPLET_HAS_COAP && (defined(CONFIG_EMBED_COGITOR_IOT_BOOT_COAP) || \
                              defined(CONFIG_EMBED_COGITOR_IOT_TRANSPORT_COAP))
    std::snprintf(out, outLen, "coap");
#elif EMBED_APPLET_HAS_MQTT
    std::snprintf(out, outLen, "mqtt");
#else
    std::snprintf(out, outLen, "coap");
#endif
    {
        embed::NvsStore nvs;
        char pref[8]{};
        if (nvs.open("applets", NVS_READONLY) == ESP_OK &&
            nvs.getString("transport", pref, sizeof(pref))) {
#if EMBED_APPLET_HAS_MQTT
            if (std::strcmp(pref, "mqtt") == 0) {
                std::snprintf(out, outLen, "mqtt");
            }
#endif
#if EMBED_APPLET_HAS_COAP
            if (std::strcmp(pref, "coap") == 0) {
                std::snprintf(out, outLen, "coap");
            }
#endif
        }
        nvs.close();
    }
#if EMBED_APPLET_HAS_COAP && EMBED_APPLET_HAS_MQTT
    if (std::strcmp(out, "coap") == 0 && !creds.hasDtlsPsk()) {
        ESP_LOGW(TAG, "coap wanted, no psk -> mqtt");
        std::snprintf(out, outLen, "mqtt");
    }
#elif EMBED_APPLET_HAS_COAP
    if (!creds.hasDtlsPsk()) {
        ESP_LOGE(TAG, "coap-only, no psk");
    }
#else
    (void)creds;
#endif
}

} // namespace

// ── MonitorService (optional; menuconfig EMBED_MONITOR_LOG) ─────────────

#if CONFIG_EMBED_MONITOR_LOG
class MonitorService : public embed::Service {
public:
    const char* serviceName() const override { return "MonitorService"; }

    void start() override {
        auto& reg = embed::ServiceRegistry::instance();
        auto* wifi = reg.getService<embed::WifiService>();
        auto* metrics = reg.getService<embed::MetricsService>();
        int mqttLinked = 0;
#if EMBED_APPLET_HAS_MQTT
        if (auto* mqtt = reg.getService<embed::MqttService>()) {
            mqtt_connected_slot_.connect(mqtt->onConnected);
            mqtt_disconnected_slot_.connect(mqtt->onDisconnected);
            mqtt_message_slot_.connect(mqtt->onMessage);
            mqttLinked = 1;
        }
#endif

        if (wifi) {
            wifi_connected_slot_.connect(wifi->onConnected);
            wifi_disconnected_slot_.connect(wifi->onDisconnected);
        }
        if (metrics) {
            metrics_slot_.connect(metrics->onMetricsCollected);
        }
        ESP_LOGD(TAG, "slots wifi=%d metrics=%d mqtt=%d",
                 wifi != nullptr, metrics != nullptr, mqttLinked);
    }

private:
    static constexpr char TAG[] = "mon";

    static void onWifiConnected(const embed::WifiConnected& msg, void* /*ctx*/) {
        ESP_LOGD(TAG, "wifi ip=%s", msg.ip.c_str());
    }

    static void onWifiDisconnected(const embed::WifiDisconnected& msg, void* /*ctx*/) {
        ESP_LOGD(TAG, "wifi down reason=%u", msg.reason);
    }

    static void onMetricsCollected(const embed::MetricsCollected& msg, void* /*ctx*/) {
        ESP_LOGD(TAG,
                 "cpu=%u%% heap=%u dram=%u/%u psram=%u up=%us wifi=%s",
                 msg.cpuUsagePercent, msg.freeHeap, msg.freeDram, msg.totalDram,
                 msg.freePsram, msg.uptimeSeconds,
                 msg.wifiConnected ? "up" : "down");
    }

#if EMBED_APPLET_HAS_MQTT
    static void onMqttConnected(const embed::MqttConnected& msg, void* /*ctx*/) {
        ESP_LOGD(TAG, "mqtt up %s", msg.brokerUri.c_str());
    }

    static void onMqttDisconnected(const embed::MqttDisconnected& msg, void* /*ctx*/) {
        ESP_LOGD(TAG, "mqtt down reason=%u", msg.reason);
    }

    static void onMqttMessage(const embed::MqttMessageReceived& msg, void* /*ctx*/) {
        ESP_LOGD(TAG, "mqtt %s len=%u", msg.topic.c_str(),
                 static_cast<unsigned>(msg.payload.len));
        // Monitor is not the owning consumer when cogitor transport is linked;
        // do not free — MqttTransport owns the blob.
        (void)msg;
    }
#endif

    embed::Slot<embed::WifiConnected> wifi_connected_slot_{onWifiConnected, this};
    embed::Slot<embed::WifiDisconnected> wifi_disconnected_slot_{onWifiDisconnected, this};
    embed::Slot<embed::MetricsCollected> metrics_slot_{onMetricsCollected, this};
#if EMBED_APPLET_HAS_MQTT
    embed::Slot<embed::MqttConnected> mqtt_connected_slot_{onMqttConnected, this};
    embed::Slot<embed::MqttDisconnected> mqtt_disconnected_slot_{onMqttDisconnected, this};
    embed::Slot<embed::MqttMessageReceived> mqtt_message_slot_{onMqttMessage, this};
#endif
};
#endif // CONFIG_EMBED_MONITOR_LOG

// ── app_main ────────────────────────────────────────────────────────────

extern "C" void app_main() {
    ESP_LOGI(TAG, "embed-framework %s", esp_app_get_description()->version);

    // GPIO 0 is a strapping pin: held at chip RESET → UART download mode.
    // Watch BOOT while the app runs; also accept a hold already in progress.
    cogitor::iot::installFactoryResetHandler();
    embed::startFactoryResetGpioWatch();

    if (embed::NvsStore::initFlash() != ESP_OK) {
        ESP_LOGE(TAG, "nvs init fail");
        embed::failUnconfirmedFirmware("nvs init failed");
        return;
    }

    // RST burst often fires during USB flash / monitor reopen — do NOT wipe creds.
    // Intentional wipe: hold BOOT (GPIO0) ~3s while app runs.
    const bool gpioHold = embed::factoryResetGpioHeld();
    (void)embed::checkRstBurstFactoryReset(); // consume counter so it does not stick
    if (gpioHold) {
        ESP_LOGW(TAG, "factory reset (BOOT)");
        cogitor::iot::factoryResetSettings();
    }

    // Before TLS / services — crash-loop here still increments and can roll back.
    embed::checkCrashLoopRollback();

    esp_err_t ret = esp_tls_init_global_ca_store();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ca store: %s", esp_err_to_name(ret));
        embed::failUnconfirmedFirmware("tls ca store failed");
        return;
    }

    ESP_LOGD(TAG, "crt bundle");
    ret = esp_crt_bundle_attach(NULL);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ca bundle: %s", esp_err_to_name(ret));
        embed::failUnconfirmedFirmware("crt bundle failed");
        return;
    }

    embed::EventLoop::instance().init();

    bool portal = embed::needsConfigPortal();
    if (portal) {
        // Recover without joining SoftAP from the PC (keeps agent internet).
        (void)tryPortalUartRestore(12000);
        portal = embed::needsConfigPortal();
    }

    const auto topicStyle =
#ifdef CONFIG_EMBED_COGITOR_IOT_TOPIC_SHORT
        cogitor::iot::TopicStyle::Short;
#else
        cogitor::iot::TopicStyle::Full;
#endif

    static std::optional<cogitor::iot::CogitorCredentials> cogitorCreds;
    if (!portal) {
        cogitorCreds = cogitor::iot::loadOrSeedCredentials(
            CONFIG_EMBED_COGITOR_IOT_PRODUCT_ID,
            CONFIG_EMBED_COGITOR_IOT_DEVICE_ID,
            CONFIG_EMBED_COGITOR_IOT_HOST,
            CONFIG_EMBED_COGITOR_IOT_ACCESS_TOKEN,
            topicStyle,
#ifdef CONFIG_EMBED_COGITOR_IOT_USE_TLS
            true,
#else
            false,
#endif
            static_cast<uint16_t>(CONFIG_EMBED_COGITOR_IOT_PORT),
            CONFIG_EMBED_COGITOR_IOT_DTLS_PSK,
            CONFIG_EMBED_COGITOR_IOT_COAP_HOST,
            static_cast<uint16_t>(CONFIG_EMBED_COGITOR_IOT_COAP_PORT));
    }

    auto& registry = embed::ServiceRegistry::instance();
#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
    auto* wifi = registry.createService<embed::WifiBridgeService>();
#else
    auto* wifi = registry.createService<embed::WifiService>();
#endif
    if (portal) {
        wifi->enableSoftAp();
    }
#if COGITOR_IOT_HAS_METRICS
    registry.createService<embed::MetricsService>();
#endif
    registry.createService<cogitor::iot::ConfigPortalService>();

    static char transportPref[8] = {};
    const bool mqttOk = !portal && cogitorCreds && cogitorCreds->isValid();
    if (mqttOk) {
        ESP_LOGD(TAG, "client=%s uri=%s style=%s",
                 cogitorCreds->clientId(), cogitorCreds->brokerUri(),
                 cogitorCreds->topicStyle() == cogitor::iot::TopicStyle::Short
                     ? "short"
                     : "full");

        resolveTransportPref(transportPref, sizeof(transportPref), *cogitorCreds);

        const bool useCoap = std::strcmp(transportPref, "coap") == 0;
#if EMBED_APPLET_HAS_MQTT
        auto* mqtt = registry.createService<embed::MqttService>(*cogitorCreds);
        if (useCoap && mqtt) {
            mqtt->setBrokerEnabled(false);
        }
#endif
#if EMBED_APPLET_HAS_COAP
        if (useCoap) {
            registry.createService<cogitor::iot::IotService>(
                *cogitorCreds, std::make_unique<cogitor::iot::CoapTransport>(*cogitorCreds));
        } else
#endif
#if EMBED_APPLET_HAS_MQTT
        {
            registry.createService<cogitor::iot::IotService>(
                *cogitorCreds, std::make_unique<cogitor::iot::MqttTransport>(*cogitorCreds));
        }
#else
        {
            ESP_LOGE(TAG, "no compiled transport for pref=%s", transportPref);
        }
#endif

#if COGITOR_IOT_HAS_METRICS
        registry.createService<cogitor::iot::MetricsTelemetryBridge>();
#endif
#if COGITOR_IOT_HAS_OTA
        registry.createService<cogitor::iot::OtaService>();
#endif
#if COGITOR_IOT_HAS_NTP
        registry.createService<cogitor::iot::NtpService>();
#endif
#if COGITOR_IOT_HAS_LOGS
        registry.createService<cogitor::iot::LogService>();
#endif
        registry.createService<cogitor::iot::DeviceInfo>();
#if EMBED_APPLET_HAS_LED
        registry.createService<embed::LedStripService>();
#if !defined(CONFIG_EMBED_APPLET_GARLAND) || CONFIG_EMBED_APPLET_GARLAND
        registry.createService<embed::GarlandService>();
#endif
#endif
#if EMBED_APPLET_HAS_LUA
        registry.createService<embed::LuaService>();
#endif
    } else if (!portal) {
        ESP_LOGW(TAG,
                 "Cogitor creds missing — config HTTP on STA; "
                 "or hold BOOT to open SoftAP portal");
    }

    // Console front-ends behind the `uart` / `rpc` catalog rows.
    registry.createService<embed::applet::ConsoleService>();

#if defined(CONFIG_EMBED_BLE_BACKEND_NETBRIDGE_SPI)
    registry.createService<embed::BleBridgeService>();
#elif defined(CONFIG_EMBED_BLE_BACKEND_INTERNAL)
    registry.createService<embed::BleService>();
#endif

#if EMBED_APPLET_HAS_HTTP
    registry.createService<embed::HttpDemoService>();
#endif

#if CONFIG_EMBED_MONITOR_LOG
    registry.createService<MonitorService>();
#endif

    ESP_LOGD(TAG, "services=%zu heap=%lu portal=%d",
             registry.count(),
             static_cast<unsigned long>(esp_get_free_heap_size()),
             portal ? 1 : 0);

    // Services must start before applet bootstrap (e.g. LedStripService::attach needs hw_).
    registry.startAll();

#if EMBED_APPLET_HAS_HTTP
    // Demo HTTP always on when Wi‑Fi STA/AP is up (same idea as STM32 SITE_SUPPORT/http).
    if (auto* httpDemo = registry.getService<embed::HttpDemoService>()) {
        httpDemo->enable();
    }
#endif

    if (mqttOk) {
        auto& applets = embed::applet::Runtime::instance();
        if (applets.mountStorage() != ESP_OK) {
            ESP_LOGW(TAG, "spiffs mount fail");
        }
        embed::applet::registerDefaultBuiltins(applets);
        cogitor::iot::registerIotApplet(applets);
#if EMBED_APPLET_HAS_LED
        embed::registerLedApplets(applets);
#endif
#if EMBED_APPLET_HAS_LUA
        embed::registerLuaApplet(applets);
#endif
#if defined(CONFIG_EMBED_APPLET_BLE) && CONFIG_EMBED_APPLET_BLE
        embed::registerBleApplets(applets);
#endif
#if EMBED_APPLET_HAS_HTTP
        embed::registerHttpDemoApplet(applets);
#endif
        applets.bootstrap(transportPref);
        if (auto* iot = registry.getService<cogitor::iot::IotService>()) {
            cogitor::iot::registerAppletRpc(*iot);
            cogitor::iot::registerDeviceRpc(*iot);
        }
        ESP_LOGD(TAG, "boot tx=%s mqtt=%d coap=%d uart=%d rpc=%d",
                 transportPref, EMBED_APPLET_HAS_MQTT, EMBED_APPLET_HAS_COAP,
                 EMBED_APPLET_HAS_UART, EMBED_APPLET_HAS_RPC);
    }

    if (portal) {
        ESP_LOGW(TAG, "portal ap=%s http://192.168.4.1/", wifi->apSsid());
    } else if (mqttOk) {
        ESP_LOGD(TAG, "ready %.*s.%.*s",
                 static_cast<int>(cogitorCreds->productId().size()),
                 cogitorCreds->productId().data(),
                 static_cast<int>(cogitorCreds->deviceId().size()),
                 cogitorCreds->deviceId().data());
    }

    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10'000));
    }
}
