#include "cogitor_iot/applet_rpc.hpp"
#include "cogitor_iot/attributes.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/telemetry.hpp"

#include "embed/registry.hpp"
#include "embed_applet/embed_applet.hpp"
#include "embed_script_lua/embed_script_lua.hpp"

#include "cJSON.h"
#include "esp_log.h"

#include <string>

namespace cogitor::iot {

static constexpr char TAG[] = "AppletRpc";

namespace {

void respond(IotService& iot, std::string_view id, const embed::applet::OpResult& r)
{
    iot.respondRpc(id, r.code, r.message, r.dataJson);
}

void onApplet(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    const std::string action = p.getString("action", "");
    auto& rt = embed::applet::Runtime::instance();

    if (action == "list") {
        respond(iot, id, {0, "ok", rt.listJson()});
        return;
    }
    if (action == "status") {
        respond(iot, id, {0, "ok", rt.statusJson()});
        return;
    }
    if (action == "info") {
        const std::string name = p.getString("name", "");
        if (!embed::applet::isValidName(name)) {
            respond(iot, id, {400, "invalid name", {}});
            return;
        }
        embed::applet::Applet* a = rt.find(name);
        const embed::applet::Factory* f = nullptr;
        // Factories are private; list missing via status. For info on missing:
        if (!a) {
            // Synthesize missing builtin info if factory exists by probing create list JSON.
            const std::string list = rt.listJson();
            cJSON* root = cJSON_Parse(list.c_str());
            bool found = false;
            if (root) {
                cJSON* arr = cJSON_GetObjectItem(root, "applets");
                cJSON* it = nullptr;
                cJSON_ArrayForEach(it, arr) {
                    cJSON* n = cJSON_GetObjectItem(it, "name");
                    if (cJSON_IsString(n) && name == n->valuestring) {
                        cJSON* data = cJSON_CreateObject();
                        cJSON_AddStringToObject(data, "name", name.c_str());
                        cJSON* kind = cJSON_GetObjectItem(it, "kind");
                        cJSON_AddStringToObject(data, "kind",
                                                cJSON_IsString(kind) ? kind->valuestring : "builtin");
                        cJSON* st = cJSON_GetObjectItem(it, "state");
                        cJSON_AddStringToObject(data, "state",
                                                cJSON_IsString(st) ? st->valuestring : "missing");
                        cJSON_AddNumberToObject(data, "ram", 0);
                        cJSON_AddNumberToObject(data, "refs", 0);
                        cJSON_AddItemToObject(data, "manifest",
                                              cJSON_Parse("{\"kind\":\"builtin\",\"abi\":1}"));
                        char* printed = cJSON_PrintUnformatted(data);
                        cJSON_Delete(data);
                        respond(iot, id, {0, "ok", printed ? printed : "{}"});
                        free(printed);
                        found = true;
                        break;
                    }
                }
                cJSON_Delete(root);
            }
            if (!found) {
                respond(iot, id, {404, "not installed", {}});
            }
            (void)f;
            return;
        }
        cJSON* data = cJSON_CreateObject();
        cJSON_AddStringToObject(data, "name", a->name());
        cJSON_AddStringToObject(data, "kind", embed::applet::kindName(a->kind()));
        cJSON_AddStringToObject(data, "state", embed::applet::stateName(a->state()));
        cJSON_AddNumberToObject(data, "ram", static_cast<double>(a->ramBytes()));
        cJSON_AddNumberToObject(data, "refs", a->refs());
        cJSON_AddStringToObject(data, "version", a->version());
        cJSON* man = cJSON_Parse(a->manifestJson().c_str());
        if (man) {
            cJSON_AddItemToObject(data, "manifest", man);
        }
        const std::string cfg = a->configJson();
        if (!cfg.empty()) {
            cJSON* c = cJSON_Parse(cfg.c_str());
            if (c) {
                cJSON_AddItemToObject(data, "config", c);
            }
        }
        char* printed = cJSON_PrintUnformatted(data);
        cJSON_Delete(data);
        respond(iot, id, {0, "ok", printed ? printed : "{}"});
        free(printed);
        return;
    }

    if (action == "create") {
        respond(iot, id, rt.create(p.getString("name", "")));
        return;
    }
    if (action == "destroy") {
        respond(iot, id, rt.destroy(p.getString("name", "")));
        return;
    }
    if (action == "start") {
        respond(iot, id, rt.start(p.getString("name", "")));
        return;
    }
    if (action == "stop") {
        respond(iot, id, rt.stop(p.getString("name", "")));
        return;
    }
    if (action == "restart") {
        respond(iot, id, rt.restart(p.getString("name", "")));
        return;
    }
    if (action == "transport.set") {
        respond(iot, id, rt.setTransport(p.getString("transport", "")));
        return;
    }
    if (action == "install") {
        embed::script::InstallRequest req;
        req.name = p.getString("name", "");
        req.url = p.getString("url", "");
        req.sha256Hex = p.getString("sha256", "");
        req.size = static_cast<size_t>(p.getInt("size", 0));
        req.signatureB64 = p.getString("signature", "");
        req.kid = p.getString("kid", "");
        req.manifestUrl = p.getString("manifestUrl", "");
        req.manifestSha256Hex = p.getString("manifestSha256", "");
        req.manifestSignatureB64 = p.getString("manifestSignature", "");
        respond(iot, id, embed::script::startInstall(req));
        return;
    }
    if (action == "install-status") {
        respond(iot, id, embed::script::installStatus(p.getString("job", "")));
        return;
    }
    if (action == "install-abort") {
        respond(iot, id, embed::script::installAbort(p.getString("job", "")));
        return;
    }
    if (action == "remove") {
        respond(iot, id, embed::script::removeScript(p.getString("name", "")));
        return;
    }
    if (action == "config-get") {
        const std::string name = p.getString("name", "");
        embed::applet::Applet* a = rt.find(name);
        if (!a) {
            respond(iot, id, {404, "not installed", {}});
            return;
        }
        const std::string cfg = a->configJson();
        if (cfg.empty()) {
            respond(iot, id, {0, "ok", "{}"});
            return;
        }
        respond(iot, id, {0, "ok", cfg});
        return;
    }
    if (action == "config-set") {
        const std::string name = p.getString("name", "");
        embed::applet::Applet* a = rt.find(name);
        if (!a) {
            respond(iot, id, {404, "not installed", {}});
            return;
        }
        std::string cfg;
        if (!p.getJson("config", cfg) || cfg.empty()) {
            respond(iot, id, {400, "bad value", {}});
            return;
        }
        // If platform sends object, rpc params store may stringify poorly; try raw.
        const esp_err_t err = a->setConfig(cfg);
        if (err == ESP_ERR_NOT_SUPPORTED) {
            respond(iot, id, {400, "unknown property", {}});
            return;
        }
        if (err == ESP_ERR_INVALID_SIZE) {
            respond(iot, id, {400, "bad value", {}});
            return;
        }
        if (err != ESP_OK) {
            respond(iot, id, {500, "storage write failed", {}});
            return;
        }
        respond(iot, id, {0, "ok", {}});
        return;
    }

    respond(iot, id, {404, "unknown action", {}});
}

void onReport(void* ctx)
{
    auto* iot = static_cast<IotService*>(ctx);
    if (iot && iot->isConnected()) {
        publishAppletReported(*iot);
    }
}

} // namespace

void publishAppletReported(IotService& iot)
{
    auto& rt = embed::applet::Runtime::instance();
    AttributeBuilder attrs;
    attrs.addRawJson("features", rt.featuresReportedJson())
        .addRawJson("apps", rt.appsReportedJson())
        .addRawJson("transport", rt.transportReportedJson());
    const int msgId = iot.publishAttributes(attrs, 1);
    ESP_LOGI(TAG, "reported apps/features msg_id=%d transport=%s", msgId, rt.activeTransport());
}

void registerAppletRpc(IotService& iot)
{
    static constexpr RpcParamDef kParams[] = {
        rpcStr("action"),
        rpcStr("name", false, ""),
        rpcStr("transport", false, ""),
        rpcStr("url", false, ""),
        rpcStr("sha256", false, ""),
        rpcInt("size", false, 0),
        rpcStr("signature", false, ""),
        rpcStr("kid", false, ""),
        rpcStr("manifestUrl", false, ""),
        rpcStr("manifestSha256", false, ""),
        rpcStr("manifestSignature", false, ""),
        rpcStr("job", false, ""),
        rpcStr("config", false, ""),
    };
    iot.rpc().add("applet", kParams, onApplet, nullptr, "Applet lifecycle / install / transport");

    embed::script::HostHooks hooks;
    hooks.ctx = &iot;
    hooks.log = [](int level, const char* msg) {
        if (level <= 2) {
            ESP_LOGE("Lua", "%s", msg ? msg : "");
        } else if (level == 3) {
            ESP_LOGW("Lua", "%s", msg ? msg : "");
        } else {
            ESP_LOGI("Lua", "%s", msg ? msg : "");
        }
    };
    hooks.publishTelemetry = [](const char* key, double value) {
        auto* iotSvc = embed::ServiceRegistry::instance().getService<IotService>();
        if (!iotSvc) {
            return;
        }
        TelemetryBuilder b;
        b.add(key, value);
        iotSvc->publishTelemetry(b, 0);
    };
    hooks.publishTelemetryStr = [](const char* key, const char* value) {
        auto* iotSvc = embed::ServiceRegistry::instance().getService<IotService>();
        if (!iotSvc) {
            return;
        }
        TelemetryBuilder b;
        b.add(key, value);
        iotSvc->publishTelemetry(b, 0);
    };
    hooks.reportAttr = [](const char* key, const char* jsonValue) {
        auto* iotSvc = embed::ServiceRegistry::instance().getService<IotService>();
        if (!iotSvc) {
            return;
        }
        AttributeBuilder attrs;
        attrs.addRawJson(key, jsonValue ? jsonValue : "null");
        iotSvc->publishAttributes(attrs, 1);
    };
    embed::script::setHostHooks(hooks);

    embed::applet::Runtime::instance().setReportCallback(onReport, &iot);
    ESP_LOGI(TAG, "RPC applet registered");
}

} // namespace cogitor::iot
