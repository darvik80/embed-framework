#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"
#include "embed_applet/script_bridge.hpp"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

struct lua_State;

namespace embed::script {

/// Lua script applet: own FreeRTOS task + bounded Lua state + attr/RPC inbox.
class LuaApplet final : public applet::Applet, public ScriptInbox {
public:
    explicit LuaApplet(std::string name);
    ~LuaApplet() override;

    const char* name() const override { return name_.c_str(); }
    const char* appletName() const override { return name_.c_str(); }
    applet::Kind kind() const override { return applet::Kind::Script; }
    applet::State state() const override { return state_; }
    size_t ramBytes() const override { return ramBytes_; }
    const char* version() const override { return version_.c_str(); }
    const char* failReason() const override { return failReason_.c_str(); }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override;
    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;

    void reloadMeta();
    static std::unique_ptr<LuaApplet> fromInstalled(std::string_view name);

    void deliverAttr(const char* key, const char* jsonValue) override;
    void deliverRpc(const char* requestId, const char* method, const char* paramsJson, int& code,
                    std::string& message, std::string& dataJson) override;

    /// Called from Lua bindings (same task as run loop).
    bool registerRpcFromLua(const char* method);
    lua_State* luaState() { return L_; }

private:
    struct Event {
        enum class Type : uint8_t { Attr, Rpc };
        Type type = Type::Attr;
        char key[48]{};
        char payload[384]{};
        char requestId[48]{};
        SemaphoreHandle_t done = nullptr;
        int* outCode = nullptr;
        std::string* outMessage = nullptr;
        std::string* outData = nullptr;
    };

    static void taskEntry(void* arg);
    void run();
    void drainEvents();
    void handleAttrEvent(const Event& ev);
    void handleRpcEvent(Event& ev);
    void* alloc(void* ptr, size_t osize, size_t nsize);
    static void* luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize);

    std::string name_;
    std::string version_{"0.0.0"};
    std::string title_;
    std::string configJson_;
    std::string failReason_;
    applet::State state_ = applet::State::Stopped;
    size_t ramBytes_ = 0;
    size_t memUsed_ = 0;
    size_t memLimit_ = 64 * 1024;
    std::atomic<bool> stopReq_{false};
    TaskHandle_t task_ = nullptr;
    lua_State* L_ = nullptr;
    QueueHandle_t queue_ = nullptr;
};

void registerLuaScriptAdopter(applet::Runtime& rt);
void discoverAndAdoptScripts(applet::Runtime& rt);

} // namespace embed::script
