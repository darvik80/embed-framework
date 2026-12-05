#pragma once

namespace cogitor::iot {

class IotService;

/// Register RPC method `applet` and wire host hooks for Lua bindings.
void registerAppletRpc(IotService& iot);

/// Publish reported.features / apps / transport (if connected).
void publishAppletReported(IotService& iot);

} // namespace cogitor::iot
