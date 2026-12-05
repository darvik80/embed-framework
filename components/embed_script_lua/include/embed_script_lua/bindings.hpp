#pragma once

struct lua_State;

namespace embed::script {

/// Push `embed` table (ABI v1) onto Lua stack and set as global.
void registerEmbedBindings(lua_State* L);

/// Host callbacks filled by cogitor_iot before scripts start.
struct HostHooks {
    void (*log)(int level, const char* msg) = nullptr;
    void (*publishTelemetry)(const char* key, double value) = nullptr;
    void (*publishTelemetryStr)(const char* key, const char* value) = nullptr;
    void (*reportAttr)(const char* key, const char* jsonValue) = nullptr;
    void* ctx = nullptr;
};

void setHostHooks(const HostHooks& hooks);
HostHooks& hostHooks();

} // namespace embed::script
