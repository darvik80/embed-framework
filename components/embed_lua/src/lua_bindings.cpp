#include "embed_lua/lua_bindings.hpp"

#include "cogitor_iot/attributes.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/telemetry.hpp"
#include "embed/registry.hpp"
#include "embed_extra/led_strip_service.hpp"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace embed::lua {

static constexpr char TAG[] = "app.lua";

namespace {

struct TimerSlot {
    esp_timer_handle_t handle = nullptr;
    int ref = LUA_NOREF;
};

static QueueHandle_t g_evtQ = nullptr;
static std::vector<TimerSlot> g_timers;
static std::vector<std::string> g_rpcMethods;
static std::vector<int> g_luaAttachedGpios;

cogitor::iot::IotService* iot()
{
    return embed::ServiceRegistry::instance().getService<cogitor::iot::IotService>();
}

embed::LedStripService* strip()
{
    return embed::ServiceRegistry::instance().getService<embed::LedStripService>();
}

int l_log_debug(lua_State* L)
{
    ESP_LOGV(TAG, "%s", luaL_checkstring(L, 1));
    return 0;
}
int l_log_info(lua_State* L)
{
    ESP_LOGD(TAG, "%s", luaL_checkstring(L, 1));
    return 0;
}
int l_log_warn(lua_State* L)
{
    ESP_LOGW(TAG, "%s", luaL_checkstring(L, 1));
    return 0;
}
int l_log_error(lua_State* L)
{
    ESP_LOGE(TAG, "%s", luaL_checkstring(L, 1));
    return 0;
}

int l_gpio_mode(lua_State* L)
{
    const int pin = luaL_checkinteger(L, 1);
    const char* mode = luaL_checkstring(L, 2);
    gpio_reset_pin(static_cast<gpio_num_t>(pin));
    if (std::strcmp(mode, "out") == 0) {
        gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_OUTPUT);
    } else {
        gpio_set_direction(static_cast<gpio_num_t>(pin), GPIO_MODE_INPUT);
    }
    return 0;
}

int l_gpio_write(lua_State* L)
{
    const int pin = luaL_checkinteger(L, 1);
    const int level = luaL_checkinteger(L, 2) ? 1 : 0;
    gpio_set_level(static_cast<gpio_num_t>(pin), level);
    return 0;
}

int l_gpio_read(lua_State* L)
{
    const int pin = luaL_checkinteger(L, 1);
    lua_pushinteger(L, gpio_get_level(static_cast<gpio_num_t>(pin)));
    return 1;
}

int l_led_attach(lua_State* L)
{
    auto* s = strip();
    if (!s) {
        return luaL_error(L, "LedStripService missing");
    }
    const int gpio = luaL_checkinteger(L, 1);
    const int count = luaL_checkinteger(L, 2);
    const int bri = luaL_optinteger(L, 3, 0);
    if (!s->attach(gpio, static_cast<uint16_t>(count), static_cast<uint8_t>(bri))) {
        return luaL_error(L, "led.attach failed");
    }
    g_luaAttachedGpios.push_back(gpio);
    return 0;
}

int l_led_detach(lua_State* L)
{
    auto* s = strip();
    if (!s) {
        return luaL_error(L, "LedStripService missing");
    }
    const int gpio = luaL_checkinteger(L, 1);
    (void)s->detach(gpio);
    g_luaAttachedGpios.erase(
        std::remove(g_luaAttachedGpios.begin(), g_luaAttachedGpios.end(), gpio),
        g_luaAttachedGpios.end());
    return 0;
}

int l_led_fill(lua_State* L)
{
    auto* s = strip();
    if (!s) {
        return luaL_error(L, "LedStripService missing");
    }
    const int gpio = luaL_checkinteger(L, 1);
    const int r = luaL_checkinteger(L, 2);
    const int g = luaL_checkinteger(L, 3);
    const int b = luaL_checkinteger(L, 4);
    if (!s->fill(gpio, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b))) {
        return luaL_error(L, "led.fill failed");
    }
    (void)s->refresh(gpio);
    return 0;
}

int l_led_set(lua_State* L)
{
    auto* s = strip();
    if (!s) {
        return luaL_error(L, "LedStripService missing");
    }
    const int gpio = luaL_checkinteger(L, 1);
    const int off = luaL_checkinteger(L, 2);
    const int len = luaL_checkinteger(L, 3);
    const int r = luaL_checkinteger(L, 4);
    const int g = luaL_checkinteger(L, 5);
    const int b = luaL_checkinteger(L, 6);
    if (!s->setRange(gpio, static_cast<uint16_t>(off), static_cast<uint16_t>(len),
                     static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b))) {
        return luaL_error(L, "led.set failed");
    }
    (void)s->refresh(gpio);
    return 0;
}

void tableToTelemetry(lua_State* L, int idx, cogitor::iot::TelemetryBuilder& b)
{
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            const char* key = lua_tostring(L, -2);
            if (lua_isboolean(L, -1)) {
                b.add(key, lua_toboolean(L, -1) != 0);
            } else if (lua_isnumber(L, -1)) {
                b.add(key, lua_tonumber(L, -1));
            } else if (lua_isstring(L, -1)) {
                b.add(key, lua_tostring(L, -1));
            }
        }
        lua_pop(L, 1);
    }
}

void tableToAttrs(lua_State* L, int idx, cogitor::iot::AttributeBuilder& b)
{
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            const char* key = lua_tostring(L, -2);
            if (lua_isboolean(L, -1)) {
                b.add(key, lua_toboolean(L, -1) != 0);
            } else if (lua_isinteger(L, -1)) {
                b.add(key, static_cast<int64_t>(lua_tointeger(L, -1)));
            } else if (lua_isnumber(L, -1)) {
                b.add(key, lua_tonumber(L, -1));
            } else if (lua_isstring(L, -1)) {
                b.add(key, lua_tostring(L, -1));
            }
        }
        lua_pop(L, 1);
    }
}

int l_iot_telemetry(lua_State* L)
{
    auto* svc = iot();
    if (!svc) {
        return luaL_error(L, "IotService missing");
    }
    luaL_checktype(L, 1, LUA_TTABLE);
    cogitor::iot::TelemetryBuilder b;
    tableToTelemetry(L, 1, b);
    (void)svc->publishTelemetry(b, 1);
    return 0;
}

int l_iot_attr(lua_State* L)
{
    auto* svc = iot();
    if (!svc) {
        return luaL_error(L, "IotService missing");
    }
    luaL_checktype(L, 1, LUA_TTABLE);
    cogitor::iot::AttributeBuilder b;
    tableToAttrs(L, 1, b);
    (void)svc->publishAttributes(b, 1);
    return 0;
}

void onLuaRpc(cogitor::iot::IotService& svc, std::string_view id,
              const cogitor::iot::RpcParams& /*p*/, void* ctx)
{
    // Minimal: acknowledge; full param marshalling deferred — scripts use echo-style.
    (void)ctx;
    svc.respondRpc(id, 0, "ok", "{}");
}

int l_iot_on_rpc(lua_State* L)
{
    auto* svc = iot();
    if (!svc) {
        return luaL_error(L, "IotService missing");
    }
    const char* method = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    // Store function in registry; handler currently returns empty ok (queue bridge later).
    lua_pushvalue(L, 2);
    (void)luaL_ref(L, LUA_REGISTRYINDEX);
    if (!svc->rpc().add(method, onLuaRpc, nullptr, "lua script RPC")) {
        return luaL_error(L, "rpc add failed");
    }
    g_rpcMethods.emplace_back(method);
    return 0;
}

int l_iot_on_desired(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TFUNCTION);
    lua_pushvalue(L, 1);
    lua_setfield(L, LUA_REGISTRYINDEX, "embed_lua_desired");
    // Hook: desired updates applied when attrs path calls into lua (v1: stored only).
    return 0;
}

static void timerCb(void* arg)
{
    auto* slot = static_cast<TimerSlot*>(arg);
    if (!slot || !g_evtQ || slot->ref == LUA_NOREF) {
        return;
    }
    Ev ev{EvType::Timer, slot->ref};
    (void)xQueueSend(g_evtQ, &ev, 0);
}

int l_every(lua_State* L)
{
    const int ms = luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    if (ms < 20) {
        return luaL_error(L, "every: ms >= 20");
    }
    if (!g_evtQ) {
        return luaL_error(L, "every: no event queue");
    }
    lua_pushvalue(L, 2);
    const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
    g_timers.push_back({});
    TimerSlot& slot = g_timers.back();
    slot.ref = ref;
    const esp_timer_create_args_t args = {
        .callback = &timerCb,
        .arg = &slot,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "lua_every",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&args, &slot.handle) != ESP_OK) {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
        g_timers.pop_back();
        return luaL_error(L, "timer create failed");
    }
    esp_timer_start_periodic(slot.handle, static_cast<uint64_t>(ms) * 1000ULL);
    return 0;
}

void setFuncs(lua_State* L, const char* global, const luaL_Reg* regs)
{
    lua_newtable(L);
    luaL_setfuncs(L, regs, 0);
    lua_setglobal(L, global);
}

} // namespace

void setEventQueue(QueueHandle_t q)
{
    g_evtQ = q;
}

bool pollEvent(lua_State* L, TickType_t waitTicks)
{
    if (!g_evtQ || !L) {
        vTaskDelay(waitTicks);
        return false;
    }
    Ev ev{};
    if (xQueueReceive(g_evtQ, &ev, waitTicks) != pdTRUE) {
        return false;
    }
    if (ev.type == EvType::Timer) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, ev.ref);
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
            ESP_LOGE(TAG, "timer: %s", lua_tostring(L, -1));
            lua_pop(L, 1);
        }
    }
    return true;
}

void registerBindings(lua_State* L)
{
    g_timers.reserve(16); // stable addresses for esp_timer .arg
    static const luaL_Reg logR[] = {
        {"debug", l_log_debug}, {"info", l_log_info}, {"warn", l_log_warn},
        {"error", l_log_error}, {nullptr, nullptr}};
    static const luaL_Reg gpioR[] = {
        {"mode", l_gpio_mode}, {"write", l_gpio_write}, {"read", l_gpio_read}, {nullptr, nullptr}};
    static const luaL_Reg ledR[] = {{"attach", l_led_attach},
                                    {"detach", l_led_detach},
                                    {"fill", l_led_fill},
                                    {"set", l_led_set},
                                    {nullptr, nullptr}};
    static const luaL_Reg iotR[] = {{"telemetry", l_iot_telemetry},
                                    {"attr", l_iot_attr},
                                    {"on_rpc", l_iot_on_rpc},
                                    {"on_desired", l_iot_on_desired},
                                    {nullptr, nullptr}};

    setFuncs(L, "log", logR);
    setFuncs(L, "gpio", gpioR);
    setFuncs(L, "led", ledR);
    setFuncs(L, "iot", iotR);
    lua_pushcfunction(L, l_every);
    lua_setglobal(L, "every");
}

void clearBindings(lua_State* L)
{
    for (auto& t : g_timers) {
        if (t.handle) {
            esp_timer_stop(t.handle);
            esp_timer_delete(t.handle);
            t.handle = nullptr;
        }
        if (L && t.ref != LUA_NOREF) {
            luaL_unref(L, LUA_REGISTRYINDEX, t.ref);
            t.ref = LUA_NOREF;
        }
    }
    g_timers.clear();

    if (auto* svc = iot()) {
        for (const auto& m : g_rpcMethods) {
            svc->rpc().remove(m.c_str());
        }
    }
    g_rpcMethods.clear();

    if (auto* s = strip()) {
        for (int g : g_luaAttachedGpios) {
            (void)s->detach(g);
        }
    }
    g_luaAttachedGpios.clear();
    g_evtQ = nullptr;
}

} // namespace embed::lua
