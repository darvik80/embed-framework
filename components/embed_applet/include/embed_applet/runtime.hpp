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

    using ReportFn = void (*)(void* ctx);

    static Runtime& instance();

    void setReportCallback(ReportFn fn, void* ctx);

    esp_err_t mountStorage();
    [[nodiscard]] bool storageMounted() const { return storageMounted_; }

    bool registerFactory(std::unique_ptr<Factory> factory);

    /// Register an already-constructed instance (e.g. discovered script).
    bool adopt(std::unique_ptr<Applet> applet);

    /// Drop instance from registry (files must be deleted by caller for scripts).
    OpResult erase(std::string_view name);

    OpResult create(std::string_view name);
    OpResult destroy(std::string_view name);
    OpResult start(std::string_view name);
    OpResult stop(std::string_view name);
    OpResult restart(std::string_view name);

    /// Schedule transport switch (~400 ms). dataJson empty; message "scheduled".
    OpResult setTransport(std::string_view transport);

    [[nodiscard]] Applet* find(std::string_view name);
    [[nodiscard]] const Applet* find(std::string_view name) const;

    [[nodiscard]] const char* activeTransport() const;
    [[nodiscard]] std::string listJson() const;
    [[nodiscard]] std::string statusJson() const;
    [[nodiscard]] std::string appsReportedJson() const;
    [[nodiscard]] std::string transportReportedJson() const;
    [[nodiscard]] std::string featuresReportedJson() const;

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
