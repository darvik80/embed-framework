#pragma once

#include "embed/embed.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"

namespace cogitor::iot {

/// On each MQTT connect: publish **reported** static attrs (dashboard reported
/// form), request **desired**, and fan desired pushes from `attributes/update`
/// into script applets (`ScriptBridge`).
class DeviceInfo : public embed::Service {
public:
    const char* serviceName() const override { return "DeviceInfo"; }

    void start() override;
    void stop() override;

private:
    IotService* iot_ = nullptr;

    embed::Slot<IotConnected> connectedSlot_{onConnected, this};
    embed::Slot<AttributeUpdate> attrUpdateSlot_{onAttrUpdate, this};
    embed::Slot<AttributeResponse> attrResponseSlot_{onAttrResponse, this};

    static void onConnected(const IotConnected& msg, void* ctx);
    static void onAttrUpdate(const AttributeUpdate& upd, void* ctx);
    static void onAttrResponse(const AttributeResponse& res, void* ctx);

    static void publishReported(IotService* iot);
};

} // namespace cogitor::iot
