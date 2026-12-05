#pragma once

namespace cogitor::iot {

class IotService;

/// Register RPC methods `applet` (lifecycle / transfer) and `cmd` (console lines).
void registerAppletRpc(IotService& iot);

/// Publish reported features / apps / transport attributes.
void publishAppletReported(IotService& iot);

} // namespace cogitor::iot
