#pragma once

#include "embed/embed.hpp"
#include "embed_applet/capability.hpp"

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <cstdint>
#include <string>
#include <string_view>

struct lua_State;

namespace embed {

/// One user script at /storage/apps/lua/main.lua on its own task.
///
/// Registered in ServiceRegistry; the `lua` capability maps enable/disable to
/// the VM lifecycle.
class LuaService : public Service, public applet::Capability {
public:
    LuaService() = default;

    const char* serviceName() const override { return "LuaService"; }

    void start() override {}          // VM is capability-gated
    void stop() override { disable(); }

    applet::State state() const override { return state_; }
    size_t ramBytes() const override;
    const char* failReason() const override { return fail_; }

    esp_err_t enable() override;
    void disable() override;

    std::string configJson() const override;
    esp_err_t setConfig(std::string_view json) override;
    static const char* manifestJson();

private:
    applet::State state_ = applet::State::Stopped;
    lua_State* L_ = nullptr;
    TaskHandle_t task_ = nullptr;
    bool taskExtStack_ = false;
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

} // namespace embed
