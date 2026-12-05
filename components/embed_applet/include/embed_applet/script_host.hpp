#pragma once

namespace embed::script {

/// Host callbacks filled by cogitor_iot before scripts start (shared by Lua/WASM).
struct HostHooks {
    void (*log)(int level, const char* msg) = nullptr;
    void (*publishTelemetry)(const char* key, double value) = nullptr;
    void (*publishTelemetryStr)(const char* key, const char* value) = nullptr;
    void (*reportAttr)(const char* key, const char* jsonValue) = nullptr;
    /// Register dynamic device RPC handled by a script (`method` must outlive until unregister).
    bool (*registerRpcMethod)(const char* method, const char* description) = nullptr;
    void (*unregisterRpcMethod)(const char* method) = nullptr;
    void* ctx = nullptr;
};

void setHostHooks(const HostHooks& hooks);
HostHooks& hostHooks();

} // namespace embed::script
