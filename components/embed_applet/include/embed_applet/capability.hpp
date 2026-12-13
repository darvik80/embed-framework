#pragma once

#include "embed_applet/applet.hpp"

#include "esp_err.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace embed::applet {

/// Mechanics behind one wire-visible capability. Implemented by services that
/// can be enabled/disabled at runtime (led, garland, lua, iot).
class Capability {
public:
    virtual ~Capability() = default;

    [[nodiscard]] virtual State state() const = 0;
    [[nodiscard]] virtual size_t ramBytes() const = 0;
    virtual esp_err_t enable() = 0;
    virtual void disable() = 0;

    [[nodiscard]] virtual const char* failReason() const { return ""; }
    [[nodiscard]] virtual std::string configJson() const { return {}; }
    virtual esp_err_t setConfig(std::string_view /*json*/) { return ESP_ERR_NOT_SUPPORTED; }
};

/// Where the lifecycle calls of a catalog row go. Console and transport rows
/// are stateful placeholders; Service rows forward to a `Capability`.
enum class Backend : uint8_t { Service = 0, Console = 1, Transport = 2 };

/// One row of the capability catalog: wire identity and manifest live here,
/// mechanics live in the referenced service (or ConsoleService / TransportManager).
struct CapabilityDef {
    const char* name = nullptr;
    Role role = Role::Normal;
    const char* version = "1.0.0";
    const char* dependsOn = nullptr;
    const char* const* softDepends = nullptr;
    std::string (*manifestFn)() = nullptr;
    size_t ramHint = 0;
    Backend backend = Backend::Service;
    bool rpcFrontend = false; // Console rows: uart (false) vs rpc (true)
    Capability* (*resolve)() = nullptr;
};

/// Live wire view of a row, supplied by the owner of the mechanics.
struct CapabilityInfo {
    State state = State::Stopped;
    size_t ram = 0;
};

using InfoFn = CapabilityInfo (*)(const CapabilityDef& def, const void* ctx);

inline constexpr size_t kMaxCapabilities = 16;

} // namespace embed::applet
