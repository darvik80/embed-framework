#include "embed_applet/capability_registry.hpp"

#include "cJSON.h"

#include <cstdlib>

namespace embed::applet {

bool CapabilityRegistry::add(const CapabilityDef& def)
{
    if (!def.name || !def.name[0] || count_ >= kMax || find(def.name)) {
        return false;
    }
    defs_[count_++] = &def;
    return true;
}

bool CapabilityRegistry::remove(std::string_view name)
{
    const int idx = indexOf(name);
    if (idx < 0) {
        return false;
    }
    size_t i = static_cast<size_t>(idx);
    for (; i + 1 < count_; ++i) {
        defs_[i] = defs_[i + 1];
    }
    defs_[count_ - 1] = nullptr;
    --count_;
    return true;
}

int CapabilityRegistry::indexOf(std::string_view name) const
{
    for (size_t i = 0; i < count_; ++i) {
        if (defs_[i] && name == defs_[i]->name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

uint8_t CapabilityRegistry::refsOf(std::string_view name, InfoFn info, const void* ctx) const
{
    if (!info) {
        return 0;
    }
    uint8_t n = 0;
    for (size_t i = 0; i < count_; ++i) {
        const auto* d = defs_[i];
        if (!d || !d->dependsOn || name != d->dependsOn) {
            continue;
        }
        if (info(*d, ctx).state == State::Running) {
            ++n;
        }
    }
    return n;
}

const CapabilityDef* CapabilityRegistry::find(std::string_view name) const
{
    const int i = indexOf(name);
    return i >= 0 ? defs_[static_cast<size_t>(i)] : nullptr;
}

const CapabilityDef* CapabilityRegistry::at(size_t index) const
{
    return index < count_ ? defs_[index] : nullptr;
}

std::string CapabilityRegistry::listJson(InfoFn info, const void* ctx) const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* arr = cJSON_AddArrayToObject(root, "applets");

    for (size_t i = 0; i < count_; ++i) {
        const auto* d = defs_[i];
        if (!d) {
            continue;
        }
        const CapabilityInfo live = info ? info(*d, ctx) : CapabilityInfo{};
        cJSON* item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "name", d->name);
        cJSON_AddStringToObject(item, "kind", "builtin");
        cJSON_AddStringToObject(item, "role", roleName(d->role));
        cJSON_AddStringToObject(item, "state", stateName(live.state));
        cJSON_AddNumberToObject(item, "ram", static_cast<double>(live.ram));
        cJSON_AddNumberToObject(item, "refs", refsOf(d->name, info, ctx));
        cJSON_AddStringToObject(item, "version", d->version);
        if (d->dependsOn && d->dependsOn[0]) {
            cJSON_AddStringToObject(item, "dependsOn", d->dependsOn);
        }
        if (d->softDepends) {
            cJSON* softArr = cJSON_AddArrayToObject(item, "softDepends");
            for (const char* const* p = d->softDepends; *p; ++p) {
                cJSON_AddItemToArray(softArr, cJSON_CreateString(*p));
            }
        }
        cJSON_AddItemToArray(arr, item);
    }

    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = printed ? printed : "{}";
    std::free(printed);
    return out;
}

std::string CapabilityRegistry::statusJson(InfoFn info, const void* ctx) const
{
    cJSON* root = cJSON_CreateObject();
    cJSON* apps = cJSON_AddObjectToObject(root, "apps");
    for (size_t i = 0; i < count_; ++i) {
        const auto* d = defs_[i];
        if (!d) {
            continue;
        }
        const CapabilityInfo live = info ? info(*d, ctx) : CapabilityInfo{};
        cJSON_AddStringToObject(apps, d->name, stateName(live.state));
    }
    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    std::string out = printed ? printed : "{}";
    std::free(printed);
    return out;
}

std::string CapabilityRegistry::appsJson(InfoFn info, const void* ctx) const
{
    cJSON* apps = cJSON_CreateObject();
    for (size_t i = 0; i < count_; ++i) {
        const auto* d = defs_[i];
        if (!d) {
            continue;
        }
        const CapabilityInfo live = info ? info(*d, ctx) : CapabilityInfo{};
        cJSON_AddStringToObject(apps, d->name, stateName(live.state));
    }
    char* printed = cJSON_PrintUnformatted(apps);
    cJSON_Delete(apps);
    std::string out = printed ? printed : "{}";
    std::free(printed);
    return out;
}

} // namespace embed::applet
