#include "embed_applet/console_service.hpp"
#include "embed_applet/console.hpp"

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>

namespace embed::applet {

static constexpr char TAG[] = "app.con";
static constexpr uint32_t kPollUs = 10 * 1000; // 10 ms
static constexpr uint32_t kRebootDelayMs = 100;

namespace {

#if defined(CONFIG_EMBED_APPLET_UART_PORT)
constexpr uart_port_t kPort = static_cast<uart_port_t>(CONFIG_EMBED_APPLET_UART_PORT);
#else
constexpr uart_port_t kPort = UART_NUM_0;
#endif

#if defined(CONFIG_EMBED_APPLET_UART_BAUD)
constexpr int kBaud = CONFIG_EMBED_APPLET_UART_BAUD;
#else
constexpr int kBaud = 115200;
#endif

esp_log_level_t g_savedLogLevel = ESP_LOG_INFO;

void uartTx(const char* data, size_t len, void*)
{
    if (data && len) {
        uart_write_bytes(kPort, data, len);
    }
}

void uartQuiet(bool quiet, void*)
{
    if (quiet) {
        g_savedLogLevel = esp_log_level_get("*");
        esp_log_level_set("*", ESP_LOG_NONE);
    } else {
        esp_log_level_set("*", g_savedLogLevel);
    }
}

void uartReboot(void*)
{
    vTaskDelay(pdMS_TO_TICKS(kRebootDelayMs));
    esp_restart();
}

// Shared by the UART console and the RPC fallback: !BOOT is a status query
// only, there is no dual-image switch on the ESP32 path yet.
bool bootStatus(const char* arg, char* out, size_t cap, void*)
{
    if (!arg || arg[0] == '\0' || std::strcmp(arg, "normal") == 0) {
        std::snprintf(out, cap, "mode=normal");
        return true;
    }
    if (std::strcmp(arg, "safe") == 0) {
        std::snprintf(out, cap, "mode=safe (noop)");
        return true;
    }
    std::snprintf(out, cap, "usage: !BOOT [normal|safe]");
    return false;
}

} // namespace

void ConsoleService::refreshHooks()
{
    Console::Hooks h{};
    if (uartEnabled_) {
        h.tx = uartTx;
        h.setQuiet = uartQuiet;
        h.reboot = uartReboot;
        h.boot = bootStatus;
    } else if (rpcEnabled_) {
        // Console replies travel through execLine(); only !BOOT needs a hook.
        h.boot = bootStatus;
    }
    Console::instance().setHooks(h);
}

esp_err_t ConsoleService::enableUart()
{
    if (uartEnabled_) {
        return ESP_OK;
    }

    if (!uart_is_driver_installed(kPort)) {
        const esp_err_t err = uart_driver_install(kPort, 1024, 1024, 0, nullptr, 0);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "uart_driver_install(%d) failed: %s", static_cast<int>(kPort),
                     esp_err_to_name(err));
            return err;
        }
        uart_config_t cfg = {};
        cfg.baud_rate = kBaud;
        cfg.data_bits = UART_DATA_8_BITS;
        cfg.parity = UART_PARITY_DISABLE;
        cfg.stop_bits = UART_STOP_BITS_1;
        cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
        cfg.source_clk = UART_SCLK_DEFAULT;
        uart_param_config(kPort, &cfg);
        driverOwned_ = true;
    } else {
        driverOwned_ = false;
    }

    uartEnabled_ = true;
    refreshHooks();

    const esp_timer_create_args_t args = {
        .callback = &ConsoleService::onPoll,
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "app_console",
        .skip_unhandled_events = true,
    };
    esp_err_t err = esp_timer_create(&args, &pollTimer_);
    if (err == ESP_OK) {
        err = esp_timer_start_periodic(pollTimer_, kPollUs);
    }
    if (err != ESP_OK) {
        if (pollTimer_) {
            esp_timer_delete(pollTimer_);
            pollTimer_ = nullptr;
        }
        uartEnabled_ = false;
        refreshHooks();
        if (driverOwned_ && uart_is_driver_installed(kPort)) {
            uart_driver_delete(kPort);
        }
        driverOwned_ = false;
        return err;
    }

    ESP_LOGD(TAG, "uart%d @ %d", static_cast<int>(kPort), kBaud);
    return ESP_OK;
}

void ConsoleService::disableUart()
{
    if (pollTimer_) {
        esp_timer_stop(pollTimer_);
        esp_timer_delete(pollTimer_);
        pollTimer_ = nullptr;
    }
    abortTransfer(false);
    uartQuiet(false, nullptr);
    if (driverOwned_ && uart_is_driver_installed(kPort)) {
        uart_driver_delete(kPort);
    }
    driverOwned_ = false;
    uartEnabled_ = false;
    refreshHooks();
    ESP_LOGD(TAG, "uart off");
}

void ConsoleService::enableRpc()
{
    if (rpcEnabled_) {
        return;
    }
    rpcEnabled_ = true;
    refreshHooks();
}

void ConsoleService::disableRpc()
{
    if (!rpcEnabled_) {
        return;
    }
    abortTransfer(false);
    rpcEnabled_ = false;
    refreshHooks();
}

void ConsoleService::abortTransfer(bool sendReply)
{
    if (Console::instance().transferActive()) {
        Console::instance().abortTransfer(sendReply);
    }
}

int ConsoleService::execRpc(const char* line, char* out, size_t cap)
{
    if (!line || !out || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    if (!consoleCommandAllowed(line)) {
        std::snprintf(out, cap, "!ERR command not allowed over RPC\n");
        return 0;
    }
    return Console::instance().execLine(line, out, cap);
}

int ConsoleService::execTransfer(const char* line, char* out, size_t cap)
{
    if (!line || !out || cap == 0) {
        return -1;
    }
    out[0] = '\0';
    if (!consoleTransferAllowed(line)) {
        std::snprintf(out, cap, "!ERR transfer line not allowed\n");
        return 0;
    }
    return Console::instance().execLine(line, out, cap);
}

void ConsoleService::onPoll(void* arg)
{
    static_cast<ConsoleService*>(arg)->pollUart();
}

void ConsoleService::pollUart()
{
    uint8_t buf[64];
    for (;;) {
        const int n = uart_read_bytes(kPort, buf, sizeof(buf), 0);
        if (n <= 0) {
            break;
        }
        Console::instance().feed(buf, static_cast<size_t>(n));
    }
}

} // namespace embed::applet
