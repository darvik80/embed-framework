#include "embed_extra/led_applet.hpp"
#include "embed_extra/led_strip_service.hpp"
#include "sdkconfig.h"
#if !defined(CONFIG_EMBED_APPLET_GARLAND) || CONFIG_EMBED_APPLET_GARLAND
#include "embed_extra/garland_applet.hpp"
#endif

#include "embed/registry.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cJSON.h"
#include "esp_log.h"

#include <cstdlib>

namespace embed {

static constexpr char TAG[] = "LedApplet";

namespace {

LedStripService* leds()
{
    return ServiceRegistry::instance().getService<LedStripService>();
}

int clampByte(int v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 255) {
        return 255;
    }
    return v;
}

void replyJson(cogitor::iot::IotService& iot,
               std::string_view id,
               int code,
               const char* message,
               cJSON* data)
{
    char* printed = data ? cJSON_PrintUnformatted(data) : nullptr;
    iot.respondRpc(id, code, message, printed ? printed : "{}");
    if (printed) {
        free(printed);
    }
    if (data) {
        cJSON_Delete(data);
    }
}

bool ledRunning()
{
    auto* a = applet::Runtime::instance().find("led");
    return a && a->state() == applet::State::Running;
}

void onLedAttach(cogitor::iot::IotService& iot,
                 std::string_view id,
                 const cogitor::iot::RpcParams& p,
                 void*)
{
    if (!ledRunning()) {
        iot.respondRpc(id, 503, "led applet is not running");
        return;
    }
    auto* strip = leds();
    if (!strip) {
        iot.respondRpc(id, 503, "led strip service not available");
        return;
    }
    int gpio = 0;
    int count = 0;
    if (!p.get("gpio", gpio) || !p.get("count", count)) {
        iot.respondRpc(id, 400, "params.gpio and params.count required");
        return;
    }
    if (gpio < 0 || count < 1 || count > 256) {
        iot.respondRpc(id, 400, "invalid gpio/count");
        return;
    }
    const int bri = clampByte(p.getInt("brightness", 0));
    if (!strip->attach(gpio, static_cast<uint16_t>(count), static_cast<uint8_t>(bri))) {
        iot.respondRpc(id, 500, "led_attach failed (gpio busy / no RMT slot)");
        return;
    }
    cJSON* data = cJSON_CreateObject();
    cJSON_AddNumberToObject(data, "gpio", gpio);
    cJSON_AddNumberToObject(data, "count", count);
    cJSON_AddNumberToObject(data, "brightness", strip->brightness(gpio));
    replyJson(iot, id, 0, "ok", data);
}

void onLedDetach(cogitor::iot::IotService& iot,
                 std::string_view id,
                 const cogitor::iot::RpcParams& p,
                 void*)
{
    if (!ledRunning()) {
        iot.respondRpc(id, 503, "led applet is not running");
        return;
    }
    auto* strip = leds();
    if (!strip) {
        iot.respondRpc(id, 503, "led strip service not available");
        return;
    }
    int gpio = 0;
    if (!p.get("gpio", gpio)) {
        iot.respondRpc(id, 400, "params.gpio required");
        return;
    }
    if (!strip->detach(gpio)) {
        iot.respondRpc(id, 404, "strip not attached on this gpio");
        return;
    }
    cJSON* data = cJSON_CreateObject();
    cJSON_AddNumberToObject(data, "gpio", gpio);
    replyJson(iot, id, 0, "ok", data);
}

void onLedList(cogitor::iot::IotService& iot,
               std::string_view id,
               const cogitor::iot::RpcParams&,
               void*)
{
    if (!ledRunning()) {
        iot.respondRpc(id, 503, "led applet is not running");
        return;
    }
    auto* strip = leds();
    if (!strip) {
        iot.respondRpc(id, 503, "led strip service not available");
        return;
    }
    LedStripInfo infos[8] = {};
    const uint8_t n = strip->list(infos, 8);
    cJSON* data = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(data, "strips");
    for (uint8_t i = 0; i < n; ++i) {
        cJSON* item = cJSON_CreateObject();
        cJSON_AddNumberToObject(item, "gpio", infos[i].gpio);
        cJSON_AddNumberToObject(item, "count", infos[i].count);
        cJSON_AddNumberToObject(item, "brightness", infos[i].brightness);
        cJSON_AddItemToArray(arr, item);
    }
    replyJson(iot, id, 0, "ok", data);
}

void onSetLed(cogitor::iot::IotService& iot,
              std::string_view id,
              const cogitor::iot::RpcParams& p,
              void*)
{
    if (!ledRunning()) {
        iot.respondRpc(id, 503, "led applet is not running");
        return;
    }
    auto* strip = leds();
    if (!strip) {
        iot.respondRpc(id, 503, "led strip service not available");
        return;
    }

    int gpio = 0;
    int offset = 0;
    int length = 0;
    if (!p.get("gpio", gpio) || !p.get("offset", offset) || !p.get("length", length)) {
        iot.respondRpc(id, 400, "params.gpio, offset and length required");
        return;
    }
    if (!strip->attached(gpio)) {
        iot.respondRpc(id, 404, "strip not attached — call led_attach first");
        return;
    }
    if (offset < 0 || length < 1 ||
        static_cast<uint32_t>(offset) + static_cast<uint32_t>(length) > strip->ledCount(gpio)) {
        iot.respondRpc(id, 400, "led range out of bounds");
        return;
    }

    const bool on = p.getBool("on", true);
    int r = clampByte(p.getInt("r", 255));
    int g = clampByte(p.getInt("g", 255));
    int b = clampByte(p.getInt("b", 255));
    if (!on) {
        r = g = b = 0;
    }

    (void)strip->setRange(gpio, static_cast<uint16_t>(offset), static_cast<uint16_t>(length),
                          static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                          static_cast<uint8_t>(b));
    iot.respondRpc(id, 0, "ok");
}

} // namespace

esp_err_t LedApplet::start()
{
    if (state_ == applet::State::Running) {
        return ESP_OK;
    }
    if (!leds()) {
        ESP_LOGE(TAG, "LedStripService missing");
        return ESP_ERR_INVALID_STATE;
    }
    registerRpc();
    state_ = applet::State::Running;
    ESP_LOGI(TAG, "started (owns strip attach/detach RPC)");
    return ESP_OK;
}

esp_err_t LedApplet::stop()
{
    if (auto* strip = leds()) {
        strip->detachAll();
    }
    unregisterRpc();
    state_ = applet::State::Stopped;
    ESP_LOGI(TAG, "stopped (strips detached)");
    return ESP_OK;
}

std::string LedApplet::manifestJson() const
{
    return "{\"kind\":\"builtin\",\"title\":\"LED strips\",\"abi\":1,"
           "\"description\":\"WS2812 attach/detach/set via RPC; owned by this applet\","
           "\"exports\":[\"led_attach\",\"led_detach\",\"led_list\",\"set_led\"]}";
}

void LedApplet::registerRpc()
{
    if (rpcRegistered_) {
        return;
    }
    auto* iot = ServiceRegistry::instance().getService<cogitor::iot::IotService>();
    if (!iot) {
        ESP_LOGW(TAG, "IotService missing — LED RPC not registered");
        return;
    }
    using cogitor::iot::rpcBool;
    using cogitor::iot::rpcInt;
    auto& rpc = iot->rpc();
    static constexpr cogitor::iot::RpcParamDef kLedAttach[] = {
        rpcInt("gpio"), rpcInt("count"), rpcInt("brightness", false, 0)};
    static constexpr cogitor::iot::RpcParamDef kLedDetach[] = {rpcInt("gpio")};
    static constexpr cogitor::iot::RpcParamDef kSetLed[] = {
        rpcInt("gpio"),
        rpcInt("offset"),
        rpcInt("length"),
        rpcInt("r", false, 255),
        rpcInt("g", false, 255),
        rpcInt("b", false, 255),
        rpcBool("on", false, true)};
    rpc.add("led_attach", kLedAttach, onLedAttach, nullptr, "Attach WS2812 strip on GPIO");
    rpc.add("led_detach", kLedDetach, onLedDetach, nullptr, "Detach strip on GPIO");
    rpc.add("led_list", onLedList, nullptr, "List attached strips");
    rpc.add("set_led", kSetLed, onSetLed, nullptr, "Set LED range color");
    rpcRegistered_ = true;
}

void LedApplet::unregisterRpc()
{
    if (!rpcRegistered_) {
        return;
    }
    if (auto* iot = ServiceRegistry::instance().getService<cogitor::iot::IotService>()) {
        auto& rpc = iot->rpc();
        rpc.remove("led_attach");
        rpc.remove("led_detach");
        rpc.remove("led_list");
        rpc.remove("set_led");
    }
    rpcRegistered_ = false;
}

void registerLedApplets(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_LED_STRIP) && CONFIG_EMBED_LED_STRIP
    rt.registerFactory(std::make_unique<LedFactory>());
#if !defined(CONFIG_EMBED_APPLET_GARLAND) || CONFIG_EMBED_APPLET_GARLAND
    rt.registerFactory(std::make_unique<GarlandFactory>());
#endif
#endif
}

} // namespace embed
