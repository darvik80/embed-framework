#pragma once

#include "embed_applet/capability.hpp"
#include "embed_applet/capability_registry.hpp"
#include "embed_applet/op_result.hpp"
#include "embed_applet/transport_manager.hpp"

#include "esp_err.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace embed::applet {

/// Central capability lifecycle: the catalog, autostart, transport selection
/// (via TransportManager). Mechanics live in services; this class only owns
/// wire identity, policy and persistence.
class Runtime {
public:
    using ReportFn = void (*)(void* ctx);
    using VisitFn = void (*)(const CapabilityDef& def, State state, void* ctx);

    static Runtime& instance();

    void setReportCallback(ReportFn fn, void* ctx);

    esp_err_t mountStorage();
    [[nodiscard]] bool storageMounted() const { return storageMounted_; }

    /// Append a descriptor to the catalog.
    bool addCapability(const CapabilityDef& def);

    /// RPC `create`: every installed capability is builtin, so known names
    /// report `builtin always present` and unknown ones 404.
    OpResult create(std::string_view name, bool fromRpc = false);
    OpResult destroy(std::string_view name);
    OpResult start(std::string_view name);
    OpResult stop(std::string_view name);

    /// Persist transport to NVS and reboot (~400 ms). Soft in-place swap left
    /// stale sockets/tasks; reboot loads only the chosen transport.
    OpResult setTransport(std::string_view transport);

    [[nodiscard]] const CapabilityDef* find(std::string_view name) const;

    [[nodiscard]] State stateOf(std::string_view name) const;
    [[nodiscard]] bool isRunning(std::string_view name) const;
    [[nodiscard]] size_t ramOf(const CapabilityDef& def) const;
    [[nodiscard]] uint8_t refsOf(const CapabilityDef& def) const;

    [[nodiscard]] std::string manifestJson(const CapabilityDef& def) const;
    [[nodiscard]] std::string configJson(const CapabilityDef& def) const;
    esp_err_t setConfig(const CapabilityDef& def, std::string_view json);
    [[nodiscard]] const char* failReason(const CapabilityDef& def) const;

    [[nodiscard]] const char* activeTransport() const;
    [[nodiscard]] std::string listJson() const;
    [[nodiscard]] std::string statusJson() const;
    [[nodiscard]] std::string appsReportedJson() const;
    [[nodiscard]] std::string transportReportedJson() const;
    [[nodiscard]] std::string featuresReportedJson() const;

    /// Scan storage + load autostart from NVS; start transport + default builtins.
    void bootstrap(const char* compiledTransport);

    void notifyChanged();

    /// Iterate catalog rows with their live state (for console !APPS).
    void forEach(VisitFn fn, void* ctx) const;

private:
    Runtime() = default;

    [[nodiscard]] CapabilityInfo infoOf(const CapabilityDef& def) const;
    static CapabilityInfo infoThunk(const CapabilityDef& def, const void* ctx);
    [[nodiscard]] Capability* resolve(const CapabilityDef& def) const;
    esp_err_t startCapability(const CapabilityDef& def);
    esp_err_t stopCapability(const CapabilityDef& def);
    void startActiveTransport();

    bool storageMounted_ = false;
    CapabilityRegistry registry_;
    TransportManager tx_;

    ReportFn reportFn_ = nullptr;
    void* reportCtx_ = nullptr;

    void persistAutostart() const;
    /// Apply NVS autostart for Normal capabilities. Returns false if key missing (first boot).
    bool loadAutostart();
    /// Start Normal capabilities (two passes for dependsOn). If `filter` non-null, only names in set.
    void startNormals(const bool* wantBySlot);
};

/// Adopt builtins enabled in menuconfig (Embed Applets + LED strip).
void registerDefaultBuiltins(Runtime& rt);

/// Mount SPIFFS partition label "storage" at /storage (idempotent).
esp_err_t mountSpiffsStorage();

} // namespace embed::applet
