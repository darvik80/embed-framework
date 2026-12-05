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
inline constexpr size_t kMaxScriptBytes = 64 * 1024;
inline constexpr size_t kMaxConfigBytes = 2 * 1024;
inline constexpr char kStorageBase[] = "/storage";
inline constexpr char kAppsDir[] = "/storage/apps";

enum class Kind : uint8_t { Builtin = 0, Script = 1 };
enum class State : uint8_t { Missing = 0, Stopped = 1, Running = 2, Failed = 3 };
enum class Role : uint8_t { Normal = 0, Transport = 1 };

[[nodiscard]] inline const char* kindName(Kind k)
{
    return k == Kind::Script ? "script" : "builtin";
}

[[nodiscard]] inline const char* stateName(State s)
{
    switch (s) {
    case State::Missing: return "missing";
    case State::Stopped: return "stopped";
    case State::Running: return "running";
    case State::Failed: return "failed";
    }
    return "missing";
}

[[nodiscard]] bool isValidName(std::string_view name);

/// Runtime instance of a builtin or script applet.
class Applet {
public:
    virtual ~Applet() = default;

    [[nodiscard]] virtual const char* name() const = 0;
    [[nodiscard]] virtual Kind kind() const = 0;
    [[nodiscard]] virtual Role role() const { return Role::Normal; }
    [[nodiscard]] virtual State state() const = 0;
    [[nodiscard]] virtual size_t ramBytes() const = 0;
    [[nodiscard]] virtual uint8_t refs() const { return 0; }
    [[nodiscard]] virtual const char* version() const = 0;

    virtual esp_err_t start() = 0;
    virtual esp_err_t stop() = 0;

    [[nodiscard]] virtual std::string manifestJson() const { return "{}"; }
    [[nodiscard]] virtual std::string configJson() const { return ""; }
    virtual esp_err_t setConfig(std::string_view /*json*/) { return ESP_ERR_NOT_SUPPORTED; }

    [[nodiscard]] virtual const char* failReason() const { return ""; }
};

/// Factory for builtin applets (create/destroy).
class Factory {
public:
    virtual ~Factory() = default;
    [[nodiscard]] virtual const char* name() const = 0;
    [[nodiscard]] virtual Role role() const { return Role::Normal; }
    [[nodiscard]] virtual const char* version() const { return "builtin"; }
    [[nodiscard]] virtual std::unique_ptr<Applet> create() = 0;
};

} // namespace embed::applet
