#pragma once

namespace cogitor::iot {

class IotService;

/// Device lifecycle / credentials RPC (echo, reboot, factory_reset, …).
/// Owned by cogitor_iot — not product demo code. Register once while IotService lives.
void registerDeviceRpc(IotService& iot);

} // namespace cogitor::iot
