#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace embed::applet {

inline constexpr size_t kMaxNameLen = 15;
/// Applet config JSON budget (storage / RPC product limit). Carried as a heap
/// blob (`payload_ref`), not inside the event-loop Message size.
inline constexpr size_t kMaxConfigBytes = 2 * 1024;
inline constexpr char kStorageBase[] = "/storage";
inline constexpr char kAppsDir[] = "/storage/apps";

enum class State : uint8_t { Missing = 0, Stopped = 1, Running = 2, Failed = 3 };
enum class Role : uint8_t { Normal = 0, Transport = 1, Core = 2 };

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

} // namespace embed::applet
