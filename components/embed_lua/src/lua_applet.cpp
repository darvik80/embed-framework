#include "embed_lua/lua_applet.hpp"
#include "embed_lua/bindings.hpp"

#include "embed_applet/script_bridge.hpp"
#include "embed_applet/script_host.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}

namespace embed::script {

static constexpr char TAG[] = "LuaApplet";

LuaApplet::LuaApplet(std::string name) : name_(std::move(name))
{
    reloadMeta();
}

LuaApplet::~LuaApplet()
{
    (void)stop();
}

std::unique_ptr<LuaApplet> LuaApplet::fromInstalled(std::string_view name)
{
    if (!applet::isValidName(name)) {
        return nullptr;
    }
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%.*s/main.lua", applet::kAppsDir,
                  static_cast<int>(name.size()), name.data());
    struct stat st {};
    if (stat(path, &st) != 0) {
        return nullptr;
    }
    return std::make_unique<LuaApplet>(std::string(name));
}

void LuaApplet::reloadMeta()
{
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/manifest.json", applet::kAppsDir, name_.c_str());
    FILE* f = std::fopen(path, "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 4096) {
        std::fclose(f);
        return;
    }
    std::string buf(static_cast<size_t>(sz), '\0');
    if (std::fread(buf.data(), 1, buf.size(), f) != buf.size()) {
        std::fclose(f);
        return;
    }
    std::fclose(f);
    cJSON* root = cJSON_Parse(buf.c_str());
    if (!root) {
        return;
    }
    if (const cJSON* v = cJSON_GetObjectItem(root, "version"); cJSON_IsString(v)) {
        version_ = v->valuestring;
    }
    if (const cJSON* t = cJSON_GetObjectItem(root, "title"); cJSON_IsString(t)) {
        title_ = t->valuestring;
    }
    cJSON_Delete(root);

    std::snprintf(path, sizeof(path), "%s/%s/config.json", applet::kAppsDir, name_.c_str());
    f = std::fopen(path, "rb");
    if (!f) {
        return;
    }
    std::fseek(f, 0, SEEK_END);
    sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz > 0 && sz <= static_cast<long>(applet::kMaxConfigBytes)) {
        configJson_.assign(static_cast<size_t>(sz), '\0');
        if (std::fread(configJson_.data(), 1, configJson_.size(), f) != configJson_.size()) {
            configJson_.clear();
        }
    }
    std::fclose(f);
}

std::string LuaApplet::manifestJson() const
{
    cJSON* o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "title", title_.empty() ? name_.c_str() : title_.c_str());
    cJSON_AddStringToObject(o, "version", version_.c_str());
    cJSON_AddStringToObject(o, "lang", "lua");
    cJSON_AddNumberToObject(o, "abi", applet::kAbiVersion);
    cJSON_AddStringToObject(o, "kind", "script");
    char* printed = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    std::string out = printed ? printed : "{}";
    free(printed);
    return out;
}

std::string LuaApplet::configJson() const { return configJson_; }

esp_err_t LuaApplet::setConfig(std::string_view json)
{
    if (json.size() > applet::kMaxConfigBytes) {
        return ESP_ERR_INVALID_SIZE;
    }
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/config.json", applet::kAppsDir, name_.c_str());
    char tmp[112];
    std::snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE* f = std::fopen(tmp, "wb");
    if (!f) {
        return ESP_FAIL;
    }
    if (std::fwrite(json.data(), 1, json.size(), f) != json.size()) {
        std::fclose(f);
        std::remove(tmp);
        return ESP_FAIL;
    }
    std::fclose(f);
    std::remove(path);
    if (std::rename(tmp, path) != 0) {
        return ESP_FAIL;
    }
    configJson_.assign(json);
    return ESP_OK;
}

void* LuaApplet::alloc(void* ptr, size_t osize, size_t nsize)
{
    if (nsize == 0) {
        if (ptr) {
            memUsed_ -= osize;
            std::free(ptr);
        }
        return nullptr;
    }
    if (memUsed_ - osize + nsize > memLimit_) {
        return nullptr;
    }
    void* nptr = std::realloc(ptr, nsize);
    if (nptr) {
        memUsed_ = memUsed_ - osize + nsize;
        ramBytes_ = memUsed_;
    }
    return nptr;
}

void* LuaApplet::luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize)
{
    return static_cast<LuaApplet*>(ud)->alloc(ptr, osize, nsize);
}

esp_err_t LuaApplet::start()
{
    if (state_ == applet::State::Running) {
        return ESP_OK;
    }
    stopReq_ = false;
    failReason_.clear();
    if (!queue_) {
        queue_ = xQueueCreate(6, sizeof(Event));
        if (!queue_) {
            failReason_ = "out of memory";
            state_ = applet::State::Failed;
            return ESP_ERR_NO_MEM;
        }
    }
    if (xTaskCreate(taskEntry, "lua_applet", 8192, this, 4, &task_) != pdPASS) {
        failReason_ = "out of memory";
        state_ = applet::State::Failed;
        return ESP_ERR_NO_MEM;
    }
    state_ = applet::State::Running;
    return ESP_OK;
}

esp_err_t LuaApplet::stop()
{
    if (state_ != applet::State::Running && !task_) {
        state_ = applet::State::Stopped;
        return ESP_OK;
    }
    stopReq_ = true;
    ScriptBridge::instance().detach(this);
    for (int i = 0; i < 50 && task_; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (task_) {
        vTaskDelete(task_);
        task_ = nullptr;
    }
    if (L_) {
        lua_close(L_);
        L_ = nullptr;
    }
    if (queue_) {
        Event ev{};
        while (xQueueReceive(queue_, &ev, 0) == pdTRUE) {
            if (ev.type == Event::Type::Rpc && ev.done) {
                if (ev.outCode) {
                    *ev.outCode = 503;
                }
                if (ev.outMessage) {
                    *ev.outMessage = "applet stopped";
                }
                xSemaphoreGive(ev.done);
            }
        }
    }
    memUsed_ = 0;
    ramBytes_ = 0;
    state_ = applet::State::Stopped;
    return ESP_OK;
}

void LuaApplet::deliverAttr(const char* key, const char* jsonValue)
{
    if (!queue_ || state_ != applet::State::Running || !key) {
        return;
    }
    Event ev{};
    ev.type = Event::Type::Attr;
    std::snprintf(ev.key, sizeof(ev.key), "%s", key);
    std::snprintf(ev.payload, sizeof(ev.payload), "%s", jsonValue ? jsonValue : "null");
    if (xQueueSend(queue_, &ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "%s attr queue full (%s)", name_.c_str(), key);
    }
}

void LuaApplet::deliverRpc(const char* requestId, const char* method, const char* paramsJson,
                           int& code, std::string& message, std::string& dataJson)
{
    code = 503;
    message = "applet runtime busy";
    dataJson.clear();
    if (!queue_ || state_ != applet::State::Running || !method) {
        return;
    }
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    if (!done) {
        return;
    }
    Event ev{};
    ev.type = Event::Type::Rpc;
    std::snprintf(ev.key, sizeof(ev.key), "%s", method);
    std::snprintf(ev.payload, sizeof(ev.payload), "%s", paramsJson ? paramsJson : "{}");
    std::snprintf(ev.requestId, sizeof(ev.requestId), "%s", requestId ? requestId : "");
    ev.done = done;
    ev.outCode = &code;
    ev.outMessage = &message;
    ev.outData = &dataJson;
    if (xQueueSend(queue_, &ev, pdMS_TO_TICKS(100)) != pdTRUE) {
        vSemaphoreDelete(done);
        return;
    }
    if (xSemaphoreTake(done, pdMS_TO_TICKS(2000)) != pdTRUE) {
        code = 408;
        message = "script timeout";
    }
    vSemaphoreDelete(done);
}

bool LuaApplet::registerRpcFromLua(const char* method)
{
    if (!method || !method[0]) {
        return false;
    }
    if (!ScriptBridge::instance().registerRpc(method, this)) {
        return false;
    }
    auto& hooks = hostHooks();
    if (hooks.registerRpcMethod &&
        !hooks.registerRpcMethod(method, "script applet RPC")) {
        ScriptBridge::instance().unregisterRpc(method);
        return false;
    }
    return true;
}

void LuaApplet::handleAttrEvent(const Event& ev)
{
    if (!L_) {
        return;
    }
    lua_getfield(L_, LUA_REGISTRYINDEX, "embed_attr_watchers");
    if (!lua_istable(L_, -1)) {
        lua_pop(L_, 1);
        return;
    }
    lua_getfield(L_, -1, ev.key);
    if (!lua_isfunction(L_, -1)) {
        // Also try wildcard "*"
        lua_pop(L_, 1);
        lua_getfield(L_, -1, "*");
    }
    if (lua_isfunction(L_, -1)) {
        lua_pushstring(L_, ev.key);
        lua_pushstring(L_, ev.payload);
        if (lua_pcall(L_, 2, 0, 0) != LUA_OK) {
            ESP_LOGW(TAG, "%s on_attr: %s", name_.c_str(), lua_tostring(L_, -1));
            lua_pop(L_, 1);
        }
    } else {
        lua_pop(L_, 1);
    }
    lua_pop(L_, 1);
}

void LuaApplet::handleRpcEvent(Event& ev)
{
    int code = 404;
    std::string message = "unknown method";
    std::string data = "{}";
    if (L_) {
        lua_getfield(L_, LUA_REGISTRYINDEX, "embed_rpc_methods");
        if (lua_istable(L_, -1)) {
            lua_getfield(L_, -1, ev.key);
            if (lua_isfunction(L_, -1)) {
                lua_pushstring(L_, ev.payload);
                if (lua_pcall(L_, 1, 3, 0) != LUA_OK) {
                    message = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "script error";
                    code = 500;
                    lua_pop(L_, 1);
                } else {
                    // 1 return: data string. 3 returns: data, message, code.
                    const int top = lua_gettop(L_);
                    (void)top;
                    if (lua_isnumber(L_, -1) && (lua_isstring(L_, -2) || lua_isnil(L_, -2))) {
                        code = static_cast<int>(lua_tointeger(L_, -1));
                        message = lua_isstring(L_, -2) ? lua_tostring(L_, -2) : "ok";
                        data = lua_isstring(L_, -3) ? lua_tostring(L_, -3) : "{}";
                        lua_pop(L_, 3);
                    } else if (lua_isstring(L_, -3) || lua_isstring(L_, -1)) {
                        // Prefer first string among returns as data.
                        if (lua_isstring(L_, -3)) {
                            data = lua_tostring(L_, -3);
                        } else if (lua_isstring(L_, -1)) {
                            data = lua_tostring(L_, -1);
                        }
                        code = 0;
                        message = "ok";
                        lua_pop(L_, 3);
                    } else {
                        code = 0;
                        message = "ok";
                        data = "{}";
                        lua_pop(L_, 3);
                    }
                }
            } else {
                lua_pop(L_, 1);
            }
        }
        lua_pop(L_, 1);
    }
    if (ev.outCode) {
        *ev.outCode = code;
    }
    if (ev.outMessage) {
        *ev.outMessage = message;
    }
    if (ev.outData) {
        *ev.outData = data;
    }
    if (ev.done) {
        xSemaphoreGive(ev.done);
    }
}

void LuaApplet::drainEvents()
{
    if (!queue_) {
        return;
    }
    Event ev{};
    while (xQueueReceive(queue_, &ev, 0) == pdTRUE) {
        if (ev.type == Event::Type::Attr) {
            handleAttrEvent(ev);
        } else {
            handleRpcEvent(ev);
        }
    }
}

void LuaApplet::taskEntry(void* arg)
{
    static_cast<LuaApplet*>(arg)->run();
    static_cast<LuaApplet*>(arg)->task_ = nullptr;
    vTaskDelete(nullptr);
}

void LuaApplet::run()
{
    char path[96];
    std::snprintf(path, sizeof(path), "%s/%s/main.lua", applet::kAppsDir, name_.c_str());

    L_ = lua_newstate(luaAlloc, this);
    if (!L_) {
        failReason_ = "out of memory";
        state_ = applet::State::Failed;
        return;
    }

    luaL_requiref(L_, LUA_GNAME, luaopen_base, 1);
    lua_pop(L_, 1);
    luaL_requiref(L_, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(L_, 1);
    luaL_requiref(L_, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(L_, 1);
    luaL_requiref(L_, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(L_, 1);
    luaL_requiref(L_, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L_, 1);

    registerEmbedBindings(L_);

    if (!configJson_.empty()) {
        lua_getglobal(L_, "embed");
        lua_pushstring(L_, configJson_.c_str());
        lua_pushcclosure(
            L_,
            [](lua_State* L) -> int {
                const char* json = lua_tostring(L, lua_upvalueindex(1));
                lua_pushstring(L, json ? json : "{}");
                return 1;
            },
            1);
        lua_setfield(L_, -2, "config");
        lua_pop(L_, 1);
    }

    lua_pushlightuserdata(L_, this);
    lua_setfield(L_, LUA_REGISTRYINDEX, "embed_self");
    lua_newtable(L_);
    lua_setfield(L_, LUA_REGISTRYINDEX, "embed_attr_watchers");
    lua_newtable(L_);
    lua_setfield(L_, LUA_REGISTRYINDEX, "embed_rpc_methods");

    ScriptBridge::instance().attach(this);

    lua_sethook(
        L_,
        [](lua_State* L, lua_Debug*) {
            lua_getfield(L, LUA_REGISTRYINDEX, "embed_self");
            auto* self = static_cast<LuaApplet*>(lua_touserdata(L, -1));
            lua_pop(L, 1);
            if (self && self->stopReq_.load()) {
                luaL_error(L, "stopped");
            }
        },
        LUA_MASKCOUNT,
        5000);

    if (luaL_loadfile(L_, path) != LUA_OK) {
        failReason_ = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "load failed";
        ESP_LOGE(TAG, "%s load: %s", name_.c_str(), failReason_.c_str());
        ScriptBridge::instance().detach(this);
        lua_close(L_);
        L_ = nullptr;
        state_ = applet::State::Failed;
        return;
    }

    if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
        failReason_ = lua_tostring(L_, -1) ? lua_tostring(L_, -1) : "runtime error";
        ESP_LOGE(TAG, "%s run: %s", name_.c_str(), failReason_.c_str());
        ScriptBridge::instance().detach(this);
        lua_close(L_);
        L_ = nullptr;
        if (!stopReq_) {
            state_ = applet::State::Failed;
        }
        return;
    }

    while (!stopReq_.load()) {
        drainEvents();
        lua_getfield(L_, LUA_REGISTRYINDEX, "embed_timers");
        if (lua_istable(L_, -1)) {
            const lua_Integer n = luaL_len(L_, -1);
            const int64_t nowMs = esp_timer_get_time() / 1000;
            for (lua_Integer i = 1; i <= n && !stopReq_; ++i) {
                lua_rawgeti(L_, -1, static_cast<int>(i));
                if (!lua_istable(L_, -1)) {
                    lua_pop(L_, 1);
                    continue;
                }
                lua_getfield(L_, -1, "ms");
                const lua_Integer period = lua_tointeger(L_, -1);
                lua_pop(L_, 1);
                lua_getfield(L_, -1, "last");
                const lua_Integer last = lua_tointeger(L_, -1);
                lua_pop(L_, 1);
                if (period > 0 && (nowMs - last) >= period) {
                    lua_pushinteger(L_, nowMs);
                    lua_setfield(L_, -2, "last");
                    lua_getfield(L_, -1, "fn");
                    if (lua_isfunction(L_, -1)) {
                        if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
                            ESP_LOGW(TAG, "%s timer: %s", name_.c_str(),
                                     lua_tostring(L_, -1));
                            lua_pop(L_, 1);
                        }
                    } else {
                        lua_pop(L_, 1);
                    }
                }
                lua_pop(L_, 1);
            }
        }
        lua_pop(L_, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    ScriptBridge::instance().detach(this);
    lua_close(L_);
    L_ = nullptr;
    memUsed_ = 0;
    ramBytes_ = 0;
    state_ = applet::State::Stopped;
}

void registerLuaScriptAdopter(applet::Runtime& rt)
{
    rt.registerScriptAdopter([](applet::Runtime& runtime, std::string_view name) -> bool {
        auto script = LuaApplet::fromInstalled(name);
        if (!script) {
            return false;
        }
        ESP_LOGI(TAG, "adopt lua %.*s", static_cast<int>(name.size()), name.data());
        return runtime.adopt(std::move(script));
    });
}

void discoverAndAdoptScripts(applet::Runtime& rt)
{
    registerLuaScriptAdopter(rt);
    DIR* dir = opendir(applet::kAppsDir);
    if (!dir) {
        return;
    }
    while (dirent* ent = readdir(dir)) {
        if (!ent->d_name[0] || ent->d_name[0] == '.') {
            continue;
        }
        if (rt.find(ent->d_name)) {
            continue;
        }
        (void)rt.adoptScript(ent->d_name);
    }
    closedir(dir);
}

} // namespace embed::script
