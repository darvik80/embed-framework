#include "cogitor_iot/device_rpc.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/rpc_params.hpp"
#include "cogitor_iot/settings.hpp"

#include "embed_core/device_settings.hpp"
#include "embed_core/firmware_slot.hpp"

#include "cJSON.h"
#include "esp_log.h"

#include <cstdlib>
#include <cstring>
#include <string>

namespace cogitor::iot {

static constexpr char TAG[] = "dev.rpc";

namespace {

void replyJson(IotService& iot, std::string_view id, int code, const char* message, cJSON* data)
{
    char* printed = data ? cJSON_PrintUnformatted(data) : nullptr;
    iot.respondRpc(id, code, message, printed ? printed : "{}");
    if (printed) {
        free(printed);
    }
    if (data) {
        cJSON_Delete(data);
    }
}

void onEcho(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    std::string msg;
    if (!p.get("msg", msg)) {
        iot.respondRpc(id, 400, "missing params.msg");
        return;
    }
    ESP_LOGW(TAG, "Echo: %s", msg.c_str());
    cJSON* data = cJSON_CreateObject();
    cJSON_AddStringToObject(data, "msg", msg.c_str());
    replyJson(iot, id, 0, "ok", data);
}

void onReboot(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    int delayMs = p.getInt("delayMs", 500);
    if (delayMs < 0) {
        delayMs = 0;
    }
    if (delayMs > 60000) {
        delayMs = 60000;
    }

    iot.respondRpc(id, 0, "ok", "{\"rebooting\":true}");
    embed::scheduleReboot(static_cast<uint32_t>(delayMs));
}

void onFactoryReset(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    bool confirm = false;
    if (!p.get("confirm", confirm) || !confirm) {
        iot.respondRpc(id, 400, "params.confirm=true required");
        return;
    }
    const esp_err_t err = factoryResetSettings();
    if (err != ESP_OK) {
        iot.respondRpc(id, 500, esp_err_to_name(err));
        return;
    }
    iot.respondRpc(id, 0, "ok", "{\"portal\":true}");
    embed::scheduleReboot(800);
}

void onConfigPortal(IotService& iot, std::string_view id, const RpcParams&, void*)
{
    const esp_err_t err = embed::requestConfigPortal();
    if (err != ESP_OK) {
        iot.respondRpc(id, 500, esp_err_to_name(err));
        return;
    }
    iot.respondRpc(id, 0, "ok", "{\"portal\":true}");
    embed::scheduleReboot(800);
}

void onImportCredentials(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    bool confirm = false;
    if (!p.get("confirm", confirm) || !confirm) {
        iot.respondRpc(id, 400, "params.confirm=true required");
        return;
    }
    std::string json;
    if (!p.get("json", json) || json.empty()) {
        iot.respondRpc(id, 400, "params.json required (credentials object as string)");
        return;
    }
    const esp_err_t err = importCredentialsJson(json.c_str());
    if (err == ESP_ERR_INVALID_ARG) {
        iot.respondRpc(id, 400, "invalid credentials JSON");
        return;
    }
    if (err != ESP_OK) {
        iot.respondRpc(id, 500, esp_err_to_name(err));
        return;
    }
    iot.respondRpc(id, 0, "ok", "{\"imported\":true}");
    embed::scheduleReboot(800);
}

void onExportCredentials(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    const bool secrets = p.getBool("secrets", false);
    if (secrets) {
        bool confirm = false;
        if (!p.get("confirm", confirm) || !confirm) {
            iot.respondRpc(id, 400, "params.confirm=true required when secrets=true");
            return;
        }
    }
    char buf[2048]{};
    const esp_err_t err = exportCredentialsJson(buf, sizeof(buf), secrets);
    if (err != ESP_OK) {
        iot.respondRpc(id, 500, esp_err_to_name(err));
        return;
    }
    iot.respondRpc(id, 0, "ok", buf);
}

void onOtaRollback(IotService& iot, std::string_view id, const RpcParams& p, void*)
{
    bool confirm = false;
    if (!p.get("confirm", confirm) || !confirm) {
        iot.respondRpc(id, 400, "params.confirm=true required");
        return;
    }
    const esp_err_t err = embed::rollbackFirmware();
    if (err == ESP_ERR_NOT_FOUND) {
        iot.respondRpc(id, 404, "no previous firmware slot");
        return;
    }
    if (err != ESP_OK) {
        iot.respondRpc(id, 500, esp_err_to_name(err));
        return;
    }
    iot.respondRpc(id, 0, "ok", "{\"rollback\":true}");
    embed::scheduleReboot(800);
}

} // namespace

void registerDeviceRpc(IotService& iot)
{
    auto& rpc = iot.rpc();

    static constexpr RpcParamDef kEcho[] = {rpcStr("msg")};
    static constexpr RpcParamDef kReboot[] = {rpcInt("delayMs", false, 500)};
    static constexpr RpcParamDef kFactoryReset[] = {rpcBool("confirm")};
    static constexpr RpcParamDef kImportCreds[] = {
        rpcBool("confirm"),
        rpcStr("json"),
    };
    static constexpr RpcParamDef kExportCreds[] = {
        rpcBool("secrets", false, false),
        rpcBool("confirm", false, false),
    };

    rpc.add("echo", kEcho, onEcho, nullptr, "Echo a string");
    rpc.add("reboot", kReboot, onReboot, nullptr, "Reboot device");
    rpc.add("restart", kReboot, onReboot, nullptr, "Restart device");
    rpc.add("factory_reset", kFactoryReset, onFactoryReset, nullptr,
            "Wipe fctry WiFi+token and reboot into config AP");
    rpc.add("config_portal", onConfigPortal, nullptr,
            "Reboot into config AP without wiping credentials");
    rpc.add("ota_rollback", kFactoryReset, onOtaRollback, nullptr,
            "Boot previous OTA slot (confirm=true)");
    rpc.add("import_credentials", kImportCreds, onImportCredentials, nullptr,
            "Import WiFi+Cogitor from JSON (confirm=true + params.json)");
    rpc.add("export_credentials", kExportCreds, onExportCredentials, nullptr,
            "Export credentials JSON (secrets=true needs confirm=true)");

    ESP_LOGD(TAG, "rpc +%u", rpc.count());
}

} // namespace cogitor::iot
