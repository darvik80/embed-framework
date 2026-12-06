#pragma once

#include "embed/embed.hpp"
#include "cogitor_iot/cogitor_iot_service.hpp"
#include "cogitor_iot/iot_features.hpp"

namespace cogitor::iot {

/// On each connect: publish **reported** static attrs (dashboard reported form).
/// Optionally request/apply **desired** when COGITOR_IOT_HAS_ATTRS + attrsEnabled.
class DeviceInfo : public embed::Service {
public:
    const char* serviceName() const override { return "DeviceInfo"; }

    void start() override;
    void stop() override;

#if COGITOR_IOT_HAS_ATTRS
    /// When false, skip desired request and ignore attribute updates (iot gate).
    void setDesiredEnabled(bool on) { desiredEnabled_ = on; }
    [[nodiscard]] bool desiredEnabled() const { return desiredEnabled_; }
#endif

private:
    IotService* iot_ = nullptr;
#if COGITOR_IOT_HAS_ATTRS
    bool desiredEnabled_ = true;
#endif

    embed::Slot<IotConnected> connectedSlot_{onConnected, this};
#if COGITOR_IOT_HAS_ATTRS
    embed::Slot<AttributeUpdate> attrUpdateSlot_{onAttrUpdate, this};
    embed::Slot<AttributeResponse> attrResponseSlot_{onAttrResponse, this};
#endif

    static void onConnected(const IotConnected& msg, void* ctx);
#if COGITOR_IOT_HAS_ATTRS
    static void onAttrUpdate(const AttributeUpdate& upd, void* ctx);
    static void onAttrResponse(const AttributeResponse& res, void* ctx);
#endif

    static void publishReported(IotService* iot);
};

} // namespace cogitor::iot
