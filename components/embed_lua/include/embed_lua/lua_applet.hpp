#pragma once

#include "embed_applet/applet.hpp"
#include "embed_applet/runtime.hpp"

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <memory>
#include <string>

struct lua_State;

namespace embed {

class LuaApplet final : public applet::Applet {
public:
    const char* name() const override { return "lua"; }
    applet::Kind kind() const override { return applet::Kind::Builtin; }
    applet::State state() const override { return state_; }
    size_t ramBytes() const override;
    const char* version() const override { return "1.0.0"; }
    const char* failReason() const override { return fail_; }

    /// Optional at call time (bindings error if missing); not hard start deps.
    const char* const* softDepends() const override
    {
        static constexpr const char* kDeps[] = {"led", "iot", nullptr};
        return kDeps;
    }

    esp_err_t start() override;
    esp_err_t stop() override;

    std::string manifestJson() const override;
    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;

    esp_err_t reloadScript();

private:
    applet::State state_ = applet::State::Stopped;
    lua_State* L_ = nullptr;
    TaskHandle_t task_ = nullptr;
    QueueHandle_t queue_ = nullptr;
    char fail_[64]{};
    uint32_t memLimit_ = 64 * 1024;
    uint32_t tickBudget_ = 100000;

    void loadConfig();
    esp_err_t saveConfig() const;

    static void taskEntry(void* arg);
    void runTask();
    esp_err_t openVm();
    void closeVm();
};

class LuaFactory final : public applet::Factory {
public:
    const char* name() const override { return "lua"; }
    std::unique_ptr<applet::Applet> create() override
    {
        return std::make_unique<LuaApplet>();
    }
};

void registerLuaApplet(applet::Runtime& rt);

} // namespace embed
