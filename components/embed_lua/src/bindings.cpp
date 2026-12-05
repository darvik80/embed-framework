#include "embed_lua/bindings.hpp"
#include "embed_lua/lua_applet.hpp"

#include "esp_log.h"

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

namespace embed::script {

namespace {

LuaApplet* self(lua_State* L)
{
    lua_getfield(L, LUA_REGISTRYINDEX, "embed_self");
    auto* a = static_cast<LuaApplet*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return a;
}

int l_log(lua_State* L)
{
    const int level = static_cast<int>(luaL_optinteger(L, 1, 3));
    const char* msg = luaL_checkstring(L, 2);
    auto& hooks = hostHooks();
    if (hooks.log) {
        hooks.log(level, msg);
    } else {
        ESP_LOGI("LuaApplet", "%s", msg ? msg : "");
    }
    return 0;
}

int l_publish_telemetry(lua_State* L)
{
    const char* key = luaL_checkstring(L, 1);
    auto& hooks = hostHooks();
    if (lua_isnumber(L, 2)) {
        const double v = lua_tonumber(L, 2);
        if (hooks.publishTelemetry) {
            hooks.publishTelemetry(key, v);
        }
    } else {
        const char* v = luaL_checkstring(L, 2);
        if (hooks.publishTelemetryStr) {
            hooks.publishTelemetryStr(key, v);
        }
    }
    return 0;
}

int l_report_attr(lua_State* L)
{
    const char* key = luaL_checkstring(L, 1);
    const char* value = luaL_checkstring(L, 2);
    auto& hooks = hostHooks();
    if (hooks.reportAttr) {
        hooks.reportAttr(key, value);
    }
    return 0;
}

int l_config(lua_State* L)
{
    lua_newtable(L);
    return 1;
}

int l_every(lua_State* L)
{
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
    const char* key = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    lua_getfield(L, LUA_REGISTRYINDEX, "embed_attr_watchers");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, "embed_attr_watchers");
    }
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, key);
    lua_pop(L, 1);
    return 0;
}

int l_rpc_register(lua_State* L)
{
    const char* method = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    LuaApplet* applet = self(L);
    if (!applet) {
        return luaL_error(L, "no applet");
    }
    lua_getfield(L, LUA_REGISTRYINDEX, "embed_rpc_methods");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, "embed_rpc_methods");
    }
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, method);
    lua_pop(L, 1);
    if (!applet->registerRpcFromLua(method)) {
        return luaL_error(L, "rpc register failed for '%s'", method);
    }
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
