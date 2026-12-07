#pragma once

#include "esp_err.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace embed::applet {

inline constexpr uint8_t kAbiVersion = 1;
inline constexpr size_t kMaxNameLen = 15;
/// Applet config JSON budget (storage / RPC product limit). Carried as a heap
/// blob (`payload_ref`), not inside the event-loop Message size.
inline constexpr size_t kMaxConfigBytes = 2 * 1024;
inline constexpr char kStorageBase[] = "/storage";
inline constexpr char kAppsDir[] = "/storage/apps";

enum class Kind : uint8_t { Builtin = 0, External = 1 };
enum class State : uint8_t { Missing = 0, Stopped = 1, Running = 2, Failed = 3 };
enum class Role : uint8_t { Normal = 0, Transport = 1, Core = 2 };

[[nodiscard]] inline const char* kindName(Kind k)
{
    switch (k) {
    case Kind::Builtin: return "builtin";
    case Kind::External: return "external";
    }
    return "builtin";
}

[[nodiscard]] inline const char* roleName(Role r)
{
    switch (r) {
    case Role::Normal: return "normal";
    case Role::Transport: return "transport";
    case Role::Core: return "core";
    }
    return "normal";
}

/// Wire names: enabled/disabled/failed (internal enum stays Running/Stopped).
[[nodiscard]] inline const char* stateName(State s)
{
    switch (s) {
    case State::Missing: return "disabled"; // should not appear for builtins after bootstrap
    case State::Stopped: return "disabled";
    case State::Running: return "enabled";
    case State::Failed: return "failed";
    }
    return "disabled";
}

[[nodiscard]] bool isValidName(std::string_view name);

/// Runtime instance of a builtin applet.
class Applet {
public:
    virtual ~Applet() = default;

    [[nodiscard]] virtual const char* name() const = 0;
    [[nodiscard]] virtual Kind kind() const = 0;
    [[nodiscard]] virtual Role role() const { return Role::Normal; }
    [[nodiscard]] virtual State state() const = 0;
    [[nodiscard]] virtual size_t ramBytes() const = 0;
    [[nodiscard]] virtual uint8_t refs() const { return refs_; }
    [[nodiscard]] virtual const char* version() const = 0;

    /// Hard dependency: must be Running before this applet can start.
    /// Runtime bumps that applet's `refs` while this one is Running.
    /// Exposed in `list` / `info` as `dependsOn` (string or omitted).
    [[nodiscard]] virtual const char* dependsOn() const { return nullptr; }

    /// Soft / informational deps (null-terminated name list, or nullptr).
    /// Not enforced by Runtime::start — UI + docs only (e.g. lua→led/iot, iot→mqtt/coap).
    /// Exposed in `list` / `info` as `softDepends` array when non-null.
    [[nodiscard]] virtual const char* const* softDepends() const { return nullptr; }

    virtual esp_err_t start() = 0;
    virtual esp_err_t stop() = 0;

    [[nodiscard]] virtual std::string manifestJson() const { return "{}"; }
    [[nodiscard]] virtual std::string configJson() const { return ""; }
    virtual esp_err_t setConfig(std::string_view /*json*/) { return ESP_ERR_NOT_SUPPORTED; }

    [[nodiscard]] virtual const char* failReason() const { return ""; }

    void addRef()
    {
        if (refs_ < 255) {
            ++refs_;
        }
    }
    void releaseRef()
    {
        if (refs_ > 0) {
            --refs_;
        }
    }

private:
    uint8_t refs_ = 0;
};

/// Factory for applets (instances materialised at bootstrap for builtins).
class Factory {
public:
    virtual ~Factory() = default;
    [[nodiscard]] virtual const char* name() const = 0;
    [[nodiscard]] virtual Kind kind() const { return Kind::Builtin; }
    [[nodiscard]] virtual Role role() const { return Role::Normal; }
    [[nodiscard]] virtual const char* version() const { return "1.0.0"; }
    [[nodiscard]] virtual std::unique_ptr<Applet> create() = 0;
};

} // namespace embed::applet
