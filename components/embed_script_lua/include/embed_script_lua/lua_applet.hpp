#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

struct lua_State;

namespace embed::script {

/// Lua script applet: own FreeRTOS task + bounded Lua state.
class LuaApplet final : public applet::Applet {
public:
    explicit LuaApplet(std::string name);
    ~LuaApplet() override;

    const char* name() const override { return name_.c_str(); }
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

    /// Load version/title from manifest.json beside main.lua.
    void reloadMeta();

    static std::unique_ptr<LuaApplet> fromInstalled(std::string_view name);

private:
    static void taskEntry(void* arg);
    void run();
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
    uint32_t instructionBudget_ = 2'000'000;
    std::atomic<bool> stopReq_{false};
    TaskHandle_t task_ = nullptr;
    lua_State* L_ = nullptr;
};

/// Discover /storage/apps/*/main.lua and adopt into Runtime.
void discoverAndAdoptScripts(applet::Runtime& rt);

} // namespace embed::script
