#pragma once

#include <string_view>

namespace cogitor::iot {

class IotService;
class RpcParams;

/// Optional handler for applet actions not handled in-core (e.g. lua `source-*`).
/// Return true if the action was consumed (response already sent).
using AppletExtraHandler = bool (*)(IotService& iot,
                                    std::string_view requestId,
                                    const RpcParams& params,
                                    void* ctx);

void setAppletExtraHandler(AppletExtraHandler handler, void* ctx);

/// Register RPC methods `applet` (lifecycle / transfer) and `cmd` (console lines).
void registerAppletRpc(IotService& iot);

/// Publish reported features / apps / transport attributes.
void publishAppletReported(IotService& iot);

} // namespace cogitor::iot
