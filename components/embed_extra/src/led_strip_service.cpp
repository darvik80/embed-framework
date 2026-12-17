#include "embed_extra/led_strip_service.hpp"
#include "embed/heap.hpp"
#include "embed/registry.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cJSON.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "led_strip.h"
#include "sdkconfig.h"
#include <cstdlib>
#include <cstring>

static const char* TAG = "led";

#ifndef CONFIG_EMBED_LED_STRIP_MAX
#define CONFIG_EMBED_LED_STRIP_MAX 4
#endif

#ifndef CONFIG_EMBED_LED_STRIP_DEFAULT_BRIGHTNESS
#define CONFIG_EMBED_LED_STRIP_DEFAULT_BRIGHTNESS 32
#endif

namespace embed {

struct LedStripService::Strip {
    led_strip_handle_t handle     = nullptr;
    uint8_t*           pixels     = nullptr;
    uint16_t           count      = 0;
    uint8_t            brightness = 255;
    int                gpio       = -1;
};

struct LedStripService::Hw {
    SemaphoreHandle_t lock = nullptr;
    uint8_t           cap  = 0;
    Strip*            strips = nullptr;
};

LedStripService::~LedStripService() {
    stop();
}

void LedStripService::start() {
    if (hw_) {
        return;
    }
    auto* hw = static_cast<Hw*>(embed::heap::callocPreferPsram(1, sizeof(Hw)));
    if (!hw) {
        ESP_LOGE(TAG, "Hw alloc failed");
        return;
    }
    hw->cap = static_cast<uint8_t>(CONFIG_EMBED_LED_STRIP_MAX);
    if (hw->cap < 1) {
        hw->cap = 1;
    }
    hw->strips = static_cast<Strip*>(
        embed::heap::callocPreferPsram(hw->cap, sizeof(Strip)));
    hw->lock = xSemaphoreCreateMutex();
    if (!hw->strips || !hw->lock) {
        ESP_LOGE(TAG, "strip table alloc failed");
        if (hw->lock) {
            vSemaphoreDelete(hw->lock);
        }
        embed::heap::free(hw->strips);
        embed::heap::free(hw);
        return;
    }
    for (uint8_t i = 0; i < hw->cap; ++i) {
        hw->strips[i].gpio = -1;
    }
    hw_ = hw;
    ESP_LOGD(TAG, "ready max=%u", hw->cap);
}

void LedStripService::stop() {
    if (!hw_) {
        return;
    }
    detachAll();
    if (hw_->lock) {
        vSemaphoreDelete(hw_->lock);
        hw_->lock = nullptr;
    }
    embed::heap::free(hw_->strips);
    hw_->strips = nullptr;
    embed::heap::free(hw_);
    hw_ = nullptr;
    ESP_LOGD(TAG, "stop");
}

LedStripService::Strip* LedStripService::find(int gpio) {
    return const_cast<Strip*>(static_cast<const LedStripService*>(this)->find(gpio));
}

const LedStripService::Strip* LedStripService::find(int gpio) const {
    if (!hw_ || gpio < 0) {
        return nullptr;
    }
    for (uint8_t i = 0; i < hw_->cap; ++i) {
        if (hw_->strips[i].gpio == gpio && hw_->strips[i].handle) {
            return &hw_->strips[i];
        }
    }
    return nullptr;
}

LedStripService::Strip* LedStripService::allocSlot() {
    if (!hw_) {
        return nullptr;
    }
    for (uint8_t i = 0; i < hw_->cap; ++i) {
        if (hw_->strips[i].gpio < 0) {
            return &hw_->strips[i];
        }
    }
    return nullptr;
}

void LedStripService::destroyStrip(Strip& s) {
    if (s.handle) {
        led_strip_clear(s.handle);
        led_strip_refresh(s.handle);
        led_strip_del(s.handle);
        s.handle = nullptr;
    }
    embed::heap::free(s.pixels);
    s.pixels = nullptr;
    s.count = 0;
    s.brightness = 0;
    s.gpio = -1;
}

bool LedStripService::attach(int gpio, uint16_t count, uint8_t brightness) {
    if (!hw_ || gpio < 0 || count < 1) {
        return false;
    }
    if (brightness == 0) {
        brightness = static_cast<uint8_t>(CONFIG_EMBED_LED_STRIP_DEFAULT_BRIGHTNESS);
    }

    xSemaphoreTake(hw_->lock, portMAX_DELAY);

    if (Strip* existing = find(gpio)) {
        ESP_LOGD(TAG, "rebind gpio=%d was=%u", gpio, existing->count);
        destroyStrip(*existing);
    }

    Strip* slot = allocSlot();
    if (!slot) {
        xSemaphoreGive(hw_->lock);
        ESP_LOGE(TAG, "no free slot (max %u) for gpio=%d", hw_->cap, gpio);
        return false;
    }

    slot->pixels = static_cast<uint8_t*>(
        embed::heap::callocPreferPsram(static_cast<size_t>(count) * 3, 1));
    if (!slot->pixels) {
        xSemaphoreGive(hw_->lock);
        ESP_LOGE(TAG, "pixel alloc failed gpio=%d count=%u", gpio, count);
        return false;
    }

    led_strip_config_t strip_config = {};
    strip_config.strip_gpio_num = gpio;
    strip_config.max_leds = count;
    strip_config.led_model = LED_MODEL_WS2812;
    strip_config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    strip_config.flags.invert_out = false;

    led_strip_rmt_config_t rmt_config = {};
    rmt_config.clk_src = RMT_CLK_SRC_DEFAULT;
    rmt_config.resolution_hz = 10 * 1000 * 1000;
    rmt_config.mem_block_symbols = 64;
    rmt_config.flags.with_dma = false;

    esp_err_t err = led_strip_new_rmt_device(&strip_config, &rmt_config, &slot->handle);
    if (err != ESP_OK) {
        embed::heap::free(slot->pixels);
        slot->pixels = nullptr;
        xSemaphoreGive(hw_->lock);
        ESP_LOGE(TAG, "RMT init failed gpio=%d: %s", gpio, esp_err_to_name(err));
        return false;
    }

    slot->gpio = gpio;
    slot->count = count;
    slot->brightness = brightness;
    led_strip_clear(slot->handle);
    led_strip_refresh(slot->handle);
    const Strip snap = *slot;
    xSemaphoreGive(hw_->lock);

    emitChanged(snap, 0, 0, 0, false);
    ESP_LOGD(TAG, "attach gpio=%d n=%u br=%u", gpio, count, brightness);
    return true;
}

bool LedStripService::detach(int gpio) {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    ESP_LOGD(TAG, "detach gpio=%d", gpio);
    destroyStrip(*s);
    xSemaphoreGive(hw_->lock);
    return true;
}

void LedStripService::detachAll() {
    if (!hw_) {
        return;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    for (uint8_t i = 0; i < hw_->cap; ++i) {
        if (hw_->strips[i].gpio >= 0) {
            destroyStrip(hw_->strips[i]);
        }
    }
    xSemaphoreGive(hw_->lock);
}

bool LedStripService::attached(int gpio) const {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    const bool ok = find(gpio) != nullptr;
    xSemaphoreGive(hw_->lock);
    return ok;
}

uint16_t LedStripService::ledCount(int gpio) const {
    if (!hw_) {
        return 0;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    const Strip* s = find(gpio);
    const uint16_t n = s ? s->count : 0;
    xSemaphoreGive(hw_->lock);
    return n;
}

uint8_t LedStripService::brightness(int gpio) const {
    if (!hw_) {
        return 0;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    const Strip* s = find(gpio);
    const uint8_t b = s ? s->brightness : 0;
    xSemaphoreGive(hw_->lock);
    return b;
}

uint8_t LedStripService::stripCount() const {
    if (!hw_) {
        return 0;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    uint8_t n = 0;
    for (uint8_t i = 0; i < hw_->cap; ++i) {
        if (hw_->strips[i].gpio >= 0) {
            ++n;
        }
    }
    xSemaphoreGive(hw_->lock);
    return n;
}

uint8_t LedStripService::list(LedStripInfo* out, uint8_t max) const {
    if (!hw_ || !out || max == 0) {
        return 0;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    uint8_t n = 0;
    for (uint8_t i = 0; i < hw_->cap && n < max; ++i) {
        const Strip& s = hw_->strips[i];
        if (s.gpio < 0) {
            continue;
        }
        out[n++] = LedStripInfo{s.gpio, s.count, s.brightness};
    }
    xSemaphoreGive(hw_->lock);
    return n;
}

bool LedStripService::setBrightness(int gpio, uint8_t brightness) {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    s->brightness = brightness;
    const bool ok = refresh(*s);
    const Strip snap = *s;
    xSemaphoreGive(hw_->lock);
    emitChanged(snap, 0, 0, 0, brightness > 0);
    return ok;
}

bool LedStripService::setPixel(int gpio, uint16_t index, uint8_t r, uint8_t g, uint8_t b) {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s || index >= s->count) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    s->pixels[index * 3 + 0] = r;
    s->pixels[index * 3 + 1] = g;
    s->pixels[index * 3 + 2] = b;
    xSemaphoreGive(hw_->lock);
    return true;
}

bool LedStripService::setRange(int gpio, uint16_t offset, uint16_t length, uint8_t r, uint8_t g, uint8_t b) {
    if (!hw_ || length == 0) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s || static_cast<uint32_t>(offset) + length > s->count) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    for (uint16_t i = 0; i < length; ++i) {
        const uint16_t idx = static_cast<uint16_t>(offset + i);
        s->pixels[idx * 3 + 0] = r;
        s->pixels[idx * 3 + 1] = g;
        s->pixels[idx * 3 + 2] = b;
    }
    const bool ok = refresh(*s);
    const Strip snap = *s;
    xSemaphoreGive(hw_->lock);
    emitChanged(snap, r, g, b, r || g || b);
    return ok;
}

bool LedStripService::fill(int gpio, uint8_t r, uint8_t g, uint8_t b) {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    for (uint16_t i = 0; i < s->count; ++i) {
        s->pixels[i * 3 + 0] = r;
        s->pixels[i * 3 + 1] = g;
        s->pixels[i * 3 + 2] = b;
    }
    const bool ok = refresh(*s);
    const Strip snap = *s;
    xSemaphoreGive(hw_->lock);
    emitChanged(snap, r, g, b, r || g || b);
    return ok;
}

bool LedStripService::clear(int gpio) {
    return fill(gpio, 0, 0, 0);
}

bool LedStripService::refresh(int gpio) {
    if (!hw_) {
        return false;
    }
    xSemaphoreTake(hw_->lock, portMAX_DELAY);
    Strip* s = find(gpio);
    if (!s) {
        xSemaphoreGive(hw_->lock);
        return false;
    }
    const bool ok = refresh(*s);
    xSemaphoreGive(hw_->lock);
    return ok;
}

bool LedStripService::refresh(Strip& s) {
    if (!s.handle || !s.pixels) {
        return false;
    }
    const uint16_t bri = s.brightness;
    for (uint16_t i = 0; i < s.count; ++i) {
        const uint8_t r = static_cast<uint8_t>((s.pixels[i * 3 + 0] * bri) / 255);
        const uint8_t g = static_cast<uint8_t>((s.pixels[i * 3 + 1] * bri) / 255);
        const uint8_t b = static_cast<uint8_t>((s.pixels[i * 3 + 2] * bri) / 255);
        led_strip_set_pixel(s.handle, i, r, g, b);
    }
    return led_strip_refresh(s.handle) == ESP_OK;
}

void LedStripService::emitChanged(const Strip& s, uint8_t r, uint8_t g, uint8_t b, bool on) {
    onChanged.emit({s.gpio, s.count, s.brightness, r, g, b, on});
}

namespace {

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

LedStripService* activeLeds()
{
    auto* s = ServiceRegistry::instance().getService<LedStripService>();
    return (s && s->active()) ? s : nullptr;
}

void onLedAttach(cogitor::iot::IotService& iot,
                 std::string_view id,
                 const cogitor::iot::RpcParams& p,
                 void*)
{
    auto* strip = activeLeds();
    if (!strip) {
        iot.respondRpc(id, 503, "led applet is not running");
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
    auto* strip = activeLeds();
    if (!strip) {
        iot.respondRpc(id, 503, "led applet is not running");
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
    auto* strip = activeLeds();
    if (!strip) {
        iot.respondRpc(id, 503, "led applet is not running");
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
    auto* strip = activeLeds();
    if (!strip) {
        iot.respondRpc(id, 503, "led applet is not running");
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

void LedStripService::registerRpc()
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

void LedStripService::unregisterRpc()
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

esp_err_t LedStripService::enable()
{
    if (active_) {
        return ESP_OK;
    }
    if (!hw_) {
        ESP_LOGE(TAG, "led service not started");
        return ESP_ERR_INVALID_STATE;
    }
    registerRpc();
    active_ = true;
    ESP_LOGD(TAG, "enabled (strip rpc)");
    return ESP_OK;
}

void LedStripService::disable()
{
    detachAll();
    unregisterRpc();
    active_ = false;
    ESP_LOGD(TAG, "disabled (detach)");
}

} // namespace embed
