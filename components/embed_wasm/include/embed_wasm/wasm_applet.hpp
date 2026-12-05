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
#include <vector>

struct M3Environment;
struct M3Runtime;
struct M3Module;

namespace embed::script {

/// WASM script applet (Wasm3): FreeRTOS task + bounded linear memory.
class WasmApplet final : public applet::Applet {
public:
    explicit WasmApplet(std::string name);
    ~WasmApplet() override;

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

    void reloadMeta();

    static std::unique_ptr<WasmApplet> fromInstalled(std::string_view name);

private:
    static void taskEntry(void* arg);
    void run();
    void teardown();

    std::string name_;
    std::string version_{"0.0.0"};
    std::string title_;
    std::string configJson_;
    std::string failReason_;
    applet::State state_ = applet::State::Stopped;
    size_t ramBytes_ = 0;
    std::vector<uint8_t> wasmBytes_;
    std::atomic<bool> stopReq_{false};
    TaskHandle_t task_ = nullptr;

    M3Environment* env_ = nullptr;
    M3Runtime* runtime_ = nullptr;
    M3Module* module_ = nullptr;
};

/// Register adopter for main.wasm dirs.
void registerWasmScriptAdopter(applet::Runtime& rt);

} // namespace embed::script
