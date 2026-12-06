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
    static constexpr size_t kMaxFactories = 12;
    static constexpr size_t kMaxInstances = 16;

    using ReportFn = void (*)(void* ctx);
    /// Returns ESP_OK when the live IotTransport was swapped.
    using TransportSwitchFn = esp_err_t (*)(const char* name, void* ctx);

    static Runtime& instance();

    void setReportCallback(ReportFn fn, void* ctx);
    void setTransportSwitchHook(TransportSwitchFn fn, void* ctx);

    esp_err_t mountStorage();
    [[nodiscard]] bool storageMounted() const { return storageMounted_; }

    bool registerFactory(std::unique_ptr<Factory> factory);

    /// Register an already-constructed instance.
    bool adopt(std::unique_ptr<Applet> applet);

    /// Drop instance from registry.
    OpResult erase(std::string_view name);

    /// Materialise instance from factory. RPC must pass `fromRpc=true` (builtins reject).
    OpResult create(std::string_view name, bool fromRpc = false);
    OpResult destroy(std::string_view name);
    OpResult start(std::string_view name);
    OpResult stop(std::string_view name);

    /// Persist transport to NVS and reboot (~400 ms). Soft in-place swap left
    /// stale sockets/tasks; reboot loads only the chosen transport.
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

    /// Scan storage + load autostart from NVS; start transport + default builtins.
    void bootstrap(const char* compiledTransport);

    void notifyChanged();

    /// Iterate installed instances (for console !APPS).
    void forEach(void (*fn)(Applet& applet, void* ctx), void* ctx);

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

    Factory* findFactory(std::string_view name);
    const Factory* findFactory(std::string_view name) const;
    int findSlotIndex(std::string_view name) const;
    void persistAutostart() const;
    /// Apply NVS autostart for Normal applets. Returns false if key missing (first boot).
    bool loadAutostart();
    /// Start Normal applets (two passes for dependsOn). If `filter` non-null, only names in set.
    void startNormals(const bool* wantBySlot);
    static void transportSwitchTask(void* arg);
};

/// Mount SPIFFS partition label "storage" at /storage (idempotent).
esp_err_t mountSpiffsStorage();

} // namespace embed::applet
