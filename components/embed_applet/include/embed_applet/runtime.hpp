#pragma once

#include "embed_applet/applet.hpp"

#include "esp_err.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace embed::applet {

/// Result of a lifecycle RPC mapped to Cogitor codes.
struct OpResult {
    int code = 0;
    const char* message = "ok";
    std::string dataJson;
};

/// Central applet registry: factories, instances, autostart, transport switch.
class Runtime {
public:
    static constexpr size_t kMaxFactories = 8;
    static constexpr size_t kMaxInstances = 16;
    static constexpr size_t kMaxScriptAdopters = 4;

    using ReportFn = void (*)(void* ctx);
    /// Returns ESP_OK when the live IotTransport was swapped.
    using TransportSwitchFn = esp_err_t (*)(const char* name, void* ctx);
    /// Try adopt installed script dir `/storage/apps/<name>`; return true if claimed.
    using ScriptAdoptFn = bool (*)(Runtime& rt, std::string_view name);

    static Runtime& instance();

    void setReportCallback(ReportFn fn, void* ctx);
    void setTransportSwitchHook(TransportSwitchFn fn, void* ctx);

    esp_err_t mountStorage();
    [[nodiscard]] bool storageMounted() const { return storageMounted_; }

    bool registerFactory(std::unique_ptr<Factory> factory);
    bool registerScriptAdopter(ScriptAdoptFn fn);

    /// Register an already-constructed instance (e.g. discovered script).
    bool adopt(std::unique_ptr<Applet> applet);
    /// Ask registered adopters to claim `/storage/apps/<name>`.
    bool adoptScript(std::string_view name);

    /// Drop instance from registry (files must be deleted by caller for scripts).
    OpResult erase(std::string_view name);

    OpResult create(std::string_view name);
    OpResult destroy(std::string_view name);
    OpResult start(std::string_view name);
    OpResult stop(std::string_view name);
    OpResult restart(std::string_view name);

    /// Schedule transport switch (~400 ms). Replies `scheduled`; IotService swaps
    /// MQTT ↔ CoAP in a worker task (both linked in the image).
    OpResult setTransport(std::string_view transport);

    [[nodiscard]] Applet* find(std::string_view name);
    [[nodiscard]] const Applet* find(std::string_view name) const;

    [[nodiscard]] const char* activeTransport() const;
    void setActiveTransportName(const char* name);
    [[nodiscard]] std::string listJson() const;
    [[nodiscard]] std::string statusJson() const;
    [[nodiscard]] std::string appsReportedJson() const;
    [[nodiscard]] std::string transportReportedJson() const;
    [[nodiscard]] std::string featuresReportedJson() const;
    /// reported.script — `{ "langs": ["lua","wasm"] }` when any engine is built.
    [[nodiscard]] std::string scriptReportedJson() const;

    /// Scan /storage/apps and load autostart from NVS.
    void bootstrap(const char* compiledTransport);

    void notifyChanged();

private:
    Runtime() = default;

    struct Slot {
        std::unique_ptr<Applet> applet;
    };

    std::array<std::unique_ptr<Factory>, kMaxFactories> factories_{};
    size_t factoryCount_ = 0;
    std::array<Slot, kMaxInstances> slots_{};
    size_t slotCount_ = 0;

    bool storageMounted_ = false;
    char compiledTransport_[8] = "mqtt";
    char pendingTransport_[8] = {};
    bool transportPending_ = false;

    ReportFn reportFn_ = nullptr;
    void* reportCtx_ = nullptr;
    TransportSwitchFn switchFn_ = nullptr;
    void* switchCtx_ = nullptr;
    std::array<ScriptAdoptFn, kMaxScriptAdopters> scriptAdopters_{};
    size_t scriptAdopterCount_ = 0;

    Factory* findFactory(std::string_view name);
    const Factory* findFactory(std::string_view name) const;
    int findSlotIndex(std::string_view name) const;
    void persistAutostart() const;
    void loadAutostart();
    void discoverScripts();
    static void transportSwitchTask(void* arg);
};

/// Mount SPIFFS partition label "storage" at /storage (idempotent).
esp_err_t mountSpiffsStorage();

} // namespace embed::applet
