#include "embed_applet/transport_manager.hpp"
#include "embed_applet/modules.hpp"

#include "embed/rtos.hpp"
#include "embed_core/device_settings.hpp"
#include "embed_core/nvs_store.hpp"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace embed::applet {

static constexpr char TAG[] = "app.tx";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsTransport[] = "transport";
static embed::Task s_appletTx;

void TransportManager::bindCompiled(const char* name)
{
    if (name && name[0]) {
        std::snprintf(active_, sizeof(active_), "%s", name);
    }
    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) == ESP_OK) {
        nvs.setString(kNvsTransport, active_);
        nvs.commit();
        nvs.close();
    }
}

OpResult TransportManager::set(std::string_view transport, bool known)
{
    if (transport != "mqtt" && transport != "coap") {
        return {400, "invalid name", {}};
    }
#if !EMBED_APPLET_HAS_MQTT
    if (transport == "mqtt") {
        return {404, "mqtt not built", {}};
    }
#endif
#if !EMBED_APPLET_HAS_COAP
    if (transport == "coap") {
        return {404, "coap not built", {}};
    }
#endif
    if (transport == active_ && !pending_) {
        return {0, "ok", {}};
    }
    if (pending_) {
        return {503, "applet runtime busy", {}};
    }
    if (!known) {
        return {404, "unknown builtin", {}};
    }

    embed::NvsStore nvs;
    if (nvs.open(kNvsNs) == ESP_OK) {
        const std::string name(transport);
        nvs.setString(kNvsTransport, name.c_str());
        nvs.commit();
        nvs.close();
    }
    std::snprintf(pendingName_, sizeof(pendingName_), "%.*s",
                  static_cast<int>(transport.size()), transport.data());
    pending_ = true;
    s_appletTx = embed::Task::create(rebootTask, "applet_tx", 6144, this, 5);
    if (!s_appletTx) {
        pending_ = false;
        return {500, "task create failed", {}};
    }
    return {0, "scheduled", {}};
}

void TransportManager::rebootTask(void* arg)
{
    auto* self = static_cast<TransportManager*>(arg);
    // Let the RPC reply leave on the current session first.
    vTaskDelay(pdMS_TO_TICKS(400));
    ESP_LOGW(TAG, "transport.set -> %s (reboot)", self->pendingName_);
    self->pending_ = false;
    // Full reboot: tear down MQTT/CoAP/libcoap completely; bootstrap reads NVS.
    embed::scheduleReboot(200);
    vTaskSuspend(nullptr);
}

} // namespace embed::applet
