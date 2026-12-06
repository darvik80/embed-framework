#include "embed_lua/lua_applet.hpp"
#include "embed_lua/lua_bindings.hpp"
#include "embed_lua/lua_source.hpp"

#include "cogitor_iot/applet_rpc.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"

#include "esp_log.h"
#include "sdkconfig.h"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace embed {

static constexpr char TAG[] = "LuaApplet";

#if defined(CONFIG_EMBED_LUA_MEM_KB)
static constexpr size_t kDefaultMem = CONFIG_EMBED_LUA_MEM_KB * 1024;
#else
static constexpr size_t kDefaultMem = 64 * 1024;
#endif

namespace {

struct AllocCtx {
    size_t used = 0;
    size_t limit = kDefaultMem;
};

void* luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize)
{
    auto* ctx = static_cast<AllocCtx*>(ud);
    if (nsize == 0) {
        if (ptr) {
            ctx->used -= osize;
            std::free(ptr);
        }
        return nullptr;
    }
    if (ctx->used - (ptr ? osize : 0) + nsize > ctx->limit) {
        return nullptr;
    }
    void* nptr = std::realloc(ptr, nsize);
    if (nptr) {
        ctx->used = ctx->used - (ptr ? osize : 0) + nsize;
    }
    return nptr;
}

AllocCtx g_alloc;

void instructionHook(lua_State* L, lua_Debug*)
{
    luaL_error(L, "instruction budget exceeded");
}

} // namespace

size_t LuaApplet::ramBytes() const
{
    return state_ == applet::State::Running ? (g_alloc.used + 4096) : 0;
}

esp_err_t LuaApplet::openVm()
{
    if (!queue_) {
        queue_ = xQueueCreate(16, sizeof(embed::lua::Ev));
        if (!queue_) {
            std::snprintf(fail_, sizeof(fail_), "event queue OOM");
            return ESP_ERR_NO_MEM;
        }
    }
    g_alloc = {};
    g_alloc.limit = memLimit_;
    L_ = lua_newstate(&luaAlloc, &g_alloc);
    if (!L_) {
        std::snprintf(fail_, sizeof(fail_), "lua_newstate OOM");
        return ESP_ERR_NO_MEM;
    }
    embed::lua::setEventQueue(queue_);
    luaL_openlibs(L_);
    embed::lua::registerBindings(L_);
    if (tickBudget_ > 0) {
        lua_sethook(L_, &instructionHook, LUA_MASKCOUNT, static_cast<int>(tickBudget_));
    }
    return ESP_OK;
}

void LuaApplet::closeVm()
{
    if (L_) {
        embed::lua::clearBindings(L_);
        lua_close(L_);
        L_ = nullptr;
    }
    if (queue_) {
        vQueueDelete(queue_);
        queue_ = nullptr;
    }
    g_alloc = {};
}

void LuaApplet::taskEntry(void* arg)
{
    static_cast<LuaApplet*>(arg)->runTask();
}

void LuaApplet::runTask()
{
    char* buf = static_cast<char*>(std::malloc(embed::lua::kSourceGetMaxBytes + 1));
    size_t sz = 0;
    if (!buf) {
        std::snprintf(fail_, sizeof(fail_), "script buffer OOM");
        state_ = applet::State::Failed;
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    const esp_err_t gr = embed::lua::sourceGet(buf, embed::lua::kSourceGetMaxBytes + 1, &sz, nullptr);
    if (gr == ESP_ERR_INVALID_SIZE) {
        std::free(buf);
        std::snprintf(fail_, sizeof(fail_), "script too large for load");
        state_ = applet::State::Failed;
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    if (gr != ESP_OK) {
        std::free(buf);
        std::snprintf(fail_, sizeof(fail_), "source get failed");
        state_ = applet::State::Failed;
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    if (sz == 0) {
        ESP_LOGW(TAG, "empty script — idle");
        std::free(buf);
        while (state_ == applet::State::Running) {
            vTaskDelay(pdMS_TO_TICKS(500));
        }
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    if (luaL_loadbuffer(L_, buf, sz, "main.lua") != LUA_OK) {
        std::snprintf(fail_, sizeof(fail_), "%s", lua_tostring(L_, -1));
        ESP_LOGE(TAG, "load: %s", fail_);
        std::free(buf);
        state_ = applet::State::Failed;
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }
    std::free(buf);

    if (lua_pcall(L_, 0, 0, 0) != LUA_OK) {
        std::snprintf(fail_, sizeof(fail_), "%s", lua_tostring(L_, -1));
        ESP_LOGE(TAG, "run: %s", fail_);
        lua_pop(L_, 1);
        state_ = applet::State::Failed;
        task_ = nullptr;
        vTaskDelete(nullptr);
        return;
    }

    ESP_LOGI(TAG, "script running");
    while (state_ == applet::State::Running) {
        (void)embed::lua::pollEvent(L_, pdMS_TO_TICKS(200));
    }
    task_ = nullptr;
    vTaskDelete(nullptr);
}

esp_err_t LuaApplet::start()
{
    if (state_ == applet::State::Running) {
        return ESP_OK;
    }
    fail_[0] = '\0';
    if (openVm() != ESP_OK) {
        state_ = applet::State::Failed;
        return ESP_FAIL;
    }
    state_ = applet::State::Running;
    const BaseType_t ok =
        xTaskCreatePinnedToCore(&LuaApplet::taskEntry, "lua_applet", 8192, this, 5, &task_, 0);
    if (ok != pdPASS) {
        closeVm();
        state_ = applet::State::Failed;
        std::snprintf(fail_, sizeof(fail_), "task create failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t LuaApplet::stop()
{
    if (state_ != applet::State::Running && state_ != applet::State::Failed) {
        return ESP_OK;
    }
    state_ = applet::State::Stopped;
    for (int i = 0; i < 50 && task_; ++i) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    closeVm();
    ESP_LOGI(TAG, "stopped");
    return ESP_OK;
}

esp_err_t LuaApplet::reloadScript()
{
    const bool was = (state_ == applet::State::Running);
    (void)stop();
    if (was) {
        return start();
    }
    return ESP_OK;
}

std::string LuaApplet::manifestJson() const
{
    return "{\"kind\":\"builtin\",\"title\":\"Lua script\",\"abi\":2,\"lang\":\"lua\","
           "\"description\":\"One user script at /storage/apps/lua/main.lua\","
           "\"ui\":{\"layout\":\"stack\",\"panels\":["
           "{\"id\":\"src\",\"type\":\"editor\",\"title\":\"main.lua\","
           "\"bind\":{\"lang\":\"lua\",\"get\":\"source-get\",\"put\":\"source-set\"}}]},"
           "\"properties\":["
           "{\"key\":\"memLimitKb\",\"type\":\"number\",\"label\":\"Lua heap KB\","
           "\"min\":16,\"max\":256,\"default\":64}]}";
}

std::string LuaApplet::configJson() const
{
    char buf[64];
    std::snprintf(buf, sizeof(buf), "{\"memLimitKb\":%lu}",
                  static_cast<unsigned long>(memLimit_ / 1024));
    return buf;
}

esp_err_t LuaApplet::setConfig(std::string_view json)
{
    const char* p = std::strstr(json.data(), "memLimitKb");
    if (!p) {
        return ESP_OK;
    }
    p = std::strchr(p, ':');
    if (!p) {
        return ESP_ERR_INVALID_ARG;
    }
    const int kb = std::atoi(p + 1);
    if (kb < 16 || kb > 256) {
        return ESP_ERR_INVALID_ARG;
    }
    memLimit_ = static_cast<uint32_t>(kb) * 1024;
    return ESP_OK;
}

namespace {

bool onLuaSourceExtra(cogitor::iot::IotService& iot,
                      std::string_view id,
                      const cogitor::iot::RpcParams& p,
                      void*)
{
    return embed::lua::handleSourceRpc(iot, id, p);
}

} // namespace

void registerLuaApplet(applet::Runtime& rt)
{
#if defined(CONFIG_EMBED_APPLET_LUA) && CONFIG_EMBED_APPLET_LUA
    rt.registerFactory(std::make_unique<LuaFactory>());
    cogitor::iot::setAppletExtraHandler(&onLuaSourceExtra, nullptr);
#else
    (void)rt;
#endif
}

} // namespace embed
