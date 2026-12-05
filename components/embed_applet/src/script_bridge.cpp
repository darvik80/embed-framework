#include "embed_applet/script_bridge.hpp"
#include "embed_applet/script_host.hpp"

#include "cJSON.h"
#include "esp_log.h"

#include <cstring>

namespace embed::script {

static constexpr char TAG[] = "ScriptBridge";

ScriptBridge& ScriptBridge::instance()
{
    static ScriptBridge b;
    return b;
}

bool ScriptBridge::attach(ScriptInbox* inbox)
{
    if (!inbox) {
        return false;
    }
    for (size_t i = 0; i < inboxCount_; ++i) {
        if (inboxes_[i] == inbox) {
            return true;
        }
    }
    if (inboxCount_ >= kMaxInboxes) {
        return false;
    }
    inboxes_[inboxCount_++] = inbox;
    ESP_LOGI(TAG, "attach %s", inbox->appletName());
    return true;
}

void ScriptBridge::detach(ScriptInbox* inbox)
{
    if (!inbox) {
        return;
    }
    unregisterAll(inbox);
    for (size_t i = 0; i < inboxCount_; ++i) {
        if (inboxes_[i] != inbox) {
            continue;
        }
        for (size_t j = i; j + 1 < inboxCount_; ++j) {
            inboxes_[j] = inboxes_[j + 1];
        }
        --inboxCount_;
        inboxes_[inboxCount_] = nullptr;
        ESP_LOGI(TAG, "detach %s", inbox->appletName());
        return;
    }
}

bool ScriptBridge::registerRpc(const char* method, ScriptInbox* owner)
{
    if (!method || !method[0] || !owner || std::strlen(method) >= sizeof(rpcs_[0].method)) {
        return false;
    }
    if (rpcOwner(method)) {
        ESP_LOGW(TAG, "rpc '%s' already registered", method);
        return false;
    }
    if (rpcCount_ >= kMaxRpc) {
        return false;
    }
    RpcMap& m = rpcs_[rpcCount_++];
    std::snprintf(m.method, sizeof(m.method), "%s", method);
    m.owner = owner;
    ESP_LOGI(TAG, "rpc '%s' → %s", method, owner->appletName());
    return true;
}

void ScriptBridge::unregisterRpc(const char* method)
{
    if (!method) {
        return;
    }
    for (size_t i = 0; i < rpcCount_; ++i) {
        if (std::strcmp(rpcs_[i].method, method) != 0) {
            continue;
        }
        if (auto& h = hostHooks(); h.unregisterRpcMethod) {
            h.unregisterRpcMethod(method);
        }
        for (size_t j = i; j + 1 < rpcCount_; ++j) {
            rpcs_[j] = rpcs_[j + 1];
        }
        --rpcCount_;
        rpcs_[rpcCount_] = {};
        return;
    }
}

void ScriptBridge::unregisterAll(ScriptInbox* owner)
{
    size_t i = 0;
    while (i < rpcCount_) {
        if (rpcs_[i].owner == owner) {
            unregisterRpc(rpcs_[i].method);
        } else {
            ++i;
        }
    }
}

ScriptInbox* ScriptBridge::rpcOwner(const char* method) const
{
    if (!method) {
        return nullptr;
    }
    for (size_t i = 0; i < rpcCount_; ++i) {
        if (std::strcmp(rpcs_[i].method, method) == 0) {
            return rpcs_[i].owner;
        }
    }
    return nullptr;
}

const char* ScriptBridge::rpcMethodCStr(const char* method) const
{
    if (!method) {
        return nullptr;
    }
    for (size_t i = 0; i < rpcCount_; ++i) {
        if (std::strcmp(rpcs_[i].method, method) == 0) {
            return rpcs_[i].method;
        }
    }
    return nullptr;
}

void ScriptBridge::dispatchDesired(std::string_view desiredObjectJson)
{
    if (desiredObjectJson.empty() || inboxCount_ == 0) {
        return;
    }
    cJSON* root = cJSON_ParseWithLength(desiredObjectJson.data(), desiredObjectJson.size());
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return;
    }
    for (cJSON* it = root->child; it; it = it->next) {
        if (!it->string || !it->string[0]) {
            continue;
        }
        char* printed = cJSON_PrintUnformatted(it);
        if (!printed) {
            continue;
        }
        for (size_t i = 0; i < inboxCount_; ++i) {
            if (inboxes_[i]) {
                inboxes_[i]->deliverAttr(it->string, printed);
            }
        }
        free(printed);
    }
    cJSON_Delete(root);
}

bool ScriptBridge::dispatchRpc(const char* method, const char* requestId, const char* paramsJson,
                               int& code, std::string& message, std::string& dataJson)
{
    ScriptInbox* owner = rpcOwner(method);
    if (!owner) {
        return false;
    }
    code = 500;
    message = "script error";
    dataJson.clear();
    owner->deliverRpc(requestId ? requestId : "", method, paramsJson ? paramsJson : "{}", code,
                      message, dataJson);
    return true;
}

} // namespace embed::script
