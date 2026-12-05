#include "cogitor_iot/applet_rpc.hpp"
#include "cogitor_iot/attributes.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"

#include "embed_applet/embed_applet.hpp"
#include "embed_applet/modules.hpp"

#include "cJSON.h"
#include "esp_log.h"

#include <cstdio>
#include <cstring>
#include <string>

namespace cogitor::iot {

static constexpr char TAG[] = "AppletRpc";

namespace {

void respond(IotService& iot, std::string_view id, const embed::applet::OpResult& r)
{
    iot.respondRpc(id, r.code, r.message, r.dataJson);
}

bool rpcConsoleRunning()
{
    auto* a = embed::applet::Runtime::instance().find("rpc");
    return a && a->state() == embed::applet::State::Running;
}

void onCmd(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    if (!rpcConsoleRunning()) {
        iot.respondRpc(id, 503, "rpc applet is not running");
        return;
    }
    const std::string line = p.getString("line", "");
    char out[embed::applet::Console::kReplyCap];
    if (embed::applet::RpcApplet::exec(line.c_str(), out, sizeof(out)) != 0) {
        iot.respondRpc(id, 400, "bad line");
        return;
    }
    cJSON* data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "reply", out);
    char* printed = cJSON_PrintUnformatted(data);
    cJSON_Delete(data);
    iot.respondRpc(id, 0, "ok", printed ? printed : "{}");
    free(printed);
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
        if (!a) {
            const std::string list = rt.listJson();
            cJSON* root = cJSON_Parse(list.c_str());
            bool found = false;
            if (root) {
                cJSON* arr = cJSON_GetObjectItem(root, "applets");
                cJSON* it = nullptr;
                cJSON_ArrayForEach(it, arr)
                {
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

    // File transfer — same !PUT/!D/!END/!ABORT lines as uart (rpc applet must run).
    if (action == "install-begin" || action == "install-chunk" || action == "install-end" ||
        action == "install-abort") {
        if (!rpcConsoleRunning()) {
            respond(iot, id, {503, "rpc applet is not running", {}});
            return;
        }
        char line[embed::applet::Console::kLineCap];
        if (action == "install-begin") {
            const std::string name = p.getString("name", "");
            const int size = p.getInt("size", 0);
            const std::string crc = p.getString("crc32", "");
            const std::string path = p.getString("path", "");
            char rel[64];
            if (!path.empty()) {
                std::snprintf(rel, sizeof(rel), "%s", path.c_str());
            } else {
                std::snprintf(rel, sizeof(rel), "apps/%s.bin", name.c_str());
            }
            std::snprintf(line, sizeof(line), "PUT flash %s %d %s", rel, size, crc.c_str());
        } else if (action == "install-chunk") {
            std::snprintf(line, sizeof(line), "D %d %s %s", p.getInt("seq", 0),
                          p.getString("crc32", "").c_str(), p.getString("data", "").c_str());
        } else if (action == "install-end") {
            std::snprintf(line, sizeof(line), "END");
        } else {
            std::snprintf(line, sizeof(line), "ABORT");
        }
        char out[embed::applet::Console::kReplyCap];
        if (embed::applet::RpcApplet::transfer(line, out, sizeof(out)) != 0) {
            respond(iot, id, {400, "bad transfer line", {}});
            return;
        }
        cJSON* data = cJSON_CreateObject();
        cJSON_AddStringToObject(data, "reply", out);
        char* printed = cJSON_PrintUnformatted(data);
        cJSON_Delete(data);
        respond(iot, id, {0, "ok", printed ? printed : "{}"});
        free(printed);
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
        respond(iot, id, {0, "ok", cfg.empty() ? "{}" : cfg});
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
        const esp_err_t err = a->setConfig(cfg);
        if (err == ESP_ERR_NOT_SUPPORTED) {
            respond(iot, id, {400, "unknown property", {}});
            return;
        }
        if (err != ESP_OK) {
            respond(iot, id, {500, "config write failed", {}});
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
        .addRawJson("transport", rt.transportReportedJson())
        .addRawJson("script", "null");
    const int msgId = iot.publishAttributes(attrs, 1);
    ESP_LOGI(TAG, "reported apps/features msg_id=%d transport=%s", msgId, rt.activeTransport());
}

void registerAppletRpc(IotService& iot)
{
    static constexpr RpcParamDef kParams[] = {
        rpcStr("action"),
        rpcStr("name", false, ""),
        rpcStr("transport", false, ""),
        rpcStr("path", false, ""),
        rpcStr("crc32", false, ""),
        rpcInt("size", false, 0),
        rpcInt("seq", false, 0),
        rpcStr("data", false, ""),
        rpcStr("config", false, ""),
    };
    iot.rpc().add("applet", kParams, onApplet, nullptr, "Applet lifecycle / transport / file transfer");

#if EMBED_APPLET_HAS_RPC
    static constexpr RpcParamDef kCmd[] = {rpcStr("line")};
    iot.rpc().add("cmd", kCmd, onCmd, nullptr, "Operator console (same commands as uart)");
#endif

    auto& rt = embed::applet::Runtime::instance();
    rt.setReportCallback(onReport, &iot);
    rt.setTransportSwitchHook(
        [](const char* name, void* ctx) -> esp_err_t {
            return static_cast<IotService*>(ctx)->switchTransport(name);
        },
        &iot);
    ESP_LOGI(TAG, "RPC applet / cmd registered");
}

} // namespace cogitor::iot
