#include "embed_script_lua/bindings.hpp"

#include "esp_log.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

namespace embed::script {

static HostHooks g_hooks{};

void setHostHooks(const HostHooks& hooks) { g_hooks = hooks; }
HostHooks& hostHooks() { return g_hooks; }

namespace {

int l_log(lua_State* L)
{
    const int level = static_cast<int>(luaL_optinteger(L, 1, 3));
    const char* msg = luaL_checkstring(L, 2);
    if (g_hooks.log) {
        g_hooks.log(level, msg);
    } else {
        ESP_LOGI("LuaApplet", "%s", msg ? msg : "");
    }
    return 0;
}

int l_publish_telemetry(lua_State* L)
{
    const char* key = luaL_checkstring(L, 1);
    if (lua_isnumber(L, 2)) {
        const double v = lua_tonumber(L, 2);
        if (g_hooks.publishTelemetry) {
            g_hooks.publishTelemetry(key, v);
        }
    } else {
        const char* v = luaL_checkstring(L, 2);
        if (g_hooks.publishTelemetryStr) {
            g_hooks.publishTelemetryStr(key, v);
        }
    }
    return 0;
}

int l_report_attr(lua_State* L)
{
    const char* key = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    if (g_hooks.reportAttr) {
        g_hooks.reportAttr(key, value);
    }
    return 0;
}

int l_config(lua_State* L)
{
    // Placeholder empty table; LuaApplet injects real config before chunk runs.
    lua_newtable(L);
    return 1;
}

int l_every(lua_State* L)
{
    // Timers: store period+function in registry table for the host task to poll.
    luaL_checkinteger(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_getfield(L, LUA_REGISTRYINDEX, "embed_timers");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, "embed_timers");
    }
    const lua_Integer n = luaL_len(L, -1) + 1;
    lua_newtable(L);
    lua_pushvalue(L, 1);
    lua_setfield(L, -2, "ms");
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, "fn");
    lua_pushinteger(L, 0);
    lua_setfield(L, -2, "last");
    lua_rawseti(L, -2, static_cast<int>(n));
    lua_pop(L, 1);
    return 0;
}

int l_on_attr(lua_State* L)
{
    luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    // Stored for future attribute routing; accepted no-op for ABI completeness.
    return 0;
}

int l_rpc_register(lua_State* L)
{
    luaL_checkstring(L, 1);
    // params table + handler accepted; host wiring in later revision.
    (void)L;
    return 0;
}

} // namespace

void registerEmbedBindings(lua_State* L)
{
    lua_newtable(L);
    lua_pushcfunction(L, l_log);
    lua_setfield(L, -2, "log");
    lua_pushcfunction(L, l_publish_telemetry);
    lua_setfield(L, -2, "publish_telemetry");
    lua_pushcfunction(L, l_report_attr);
    lua_setfield(L, -2, "report_attr");
    lua_pushcfunction(L, l_rpc_register);
    lua_setfield(L, -2, "rpc_register");
    lua_pushcfunction(L, l_config);
    lua_setfield(L, -2, "config");
    lua_pushcfunction(L, l_every);
    lua_setfield(L, -2, "every");
    lua_pushcfunction(L, l_on_attr);
    lua_setfield(L, -2, "on_attr");
    lua_setglobal(L, "embed");
}

} // namespace embed::script
