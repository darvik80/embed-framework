#pragma once

#include "embed_applet/capability.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace embed::applet {

/// Ordered capability catalog and the single source of the JSON the platform
/// consumes (`list`, `status`, `reported.apps`). Holds descriptors only; live
/// state comes through an `InfoFn` supplied by the owner of the mechanics.
class CapabilityRegistry {
public:
    static constexpr size_t kMax = kMaxCapabilities;

    CapabilityRegistry() = default;

    /// Append a descriptor. Rejects duplicates and overflow.
    bool add(const CapabilityDef& def);

    /// Drop a descriptor by name.
    bool remove(std::string_view name);

    [[nodiscard]] const CapabilityDef* find(std::string_view name) const;
    [[nodiscard]] const CapabilityDef* at(size_t index) const;
    [[nodiscard]] size_t size() const { return count_; }
    [[nodiscard]] bool full() const { return count_ >= kMax; }

    /// Running rows that declare `name` as `dependsOn` (wire `refs`).
    [[nodiscard]] uint8_t refsOf(std::string_view name, InfoFn info, const void* ctx) const;

    [[nodiscard]] std::string listJson(InfoFn info, const void* ctx) const;   // {"applets":[...]}
    [[nodiscard]] std::string statusJson(InfoFn info, const void* ctx) const; // {"apps":{name:state}}
    [[nodiscard]] std::string appsJson(InfoFn info, const void* ctx) const;   // {name:state}

private:
    [[nodiscard]] int indexOf(std::string_view name) const;

    const CapabilityDef* defs_[kMax]{};
    size_t count_ = 0;
};

} // namespace embed::applet
