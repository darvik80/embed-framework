#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace embed::script {

/// Inbox implemented by a running script engine (Lua / WASM task).
class ScriptInbox {
public:
    virtual ~ScriptInbox() = default;
    [[nodiscard]] virtual const char* appletName() const = 0;

    /// Desired attribute `key` → JSON value text (number/bool/string/object).
    virtual void deliverAttr(const char* key, const char* jsonValue) = 0;

    /// Blocking RPC into script task. Fill code/message/dataJson.
    virtual void deliverRpc(const char* requestId, const char* method, const char* paramsJson,
                            int& code, std::string& message, std::string& dataJson) = 0;
};

/// Fan-out desired attrs + map script RPC method names → inbox.
class ScriptBridge {
public:
    static constexpr size_t kMaxInboxes = 8;
    static constexpr size_t kMaxRpc = 16;

    static ScriptBridge& instance();

    bool attach(ScriptInbox* inbox);
    void detach(ScriptInbox* inbox);

    bool registerRpc(const char* method, ScriptInbox* owner);
    void unregisterRpc(const char* method);
    void unregisterAll(ScriptInbox* owner);

    /// `desired` object JSON, e.g. `{"periodS":10,"mode":"auto"}`.
    void dispatchDesired(std::string_view desiredObjectJson);

    /// Returns false if method not owned by a script.
    bool dispatchRpc(const char* method, const char* requestId, const char* paramsJson,
                     int& code, std::string& message, std::string& dataJson);

    [[nodiscard]] ScriptInbox* rpcOwner(const char* method) const;
    /// Stable C-string for RpcRegistry ctx (points into internal map).
    [[nodiscard]] const char* rpcMethodCStr(const char* method) const;

private:
    ScriptBridge() = default;

    ScriptInbox* inboxes_[kMaxInboxes]{};
    size_t inboxCount_ = 0;

    struct RpcMap {
        char method[32]{};
        ScriptInbox* owner = nullptr;
    };
    RpcMap rpcs_[kMaxRpc]{};
    size_t rpcCount_ = 0;
};

} // namespace embed::script
