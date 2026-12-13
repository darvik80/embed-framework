#pragma once

#include "embed_applet/runtime.hpp"

namespace cogitor::iot {

/// Register the `iot` catalog row (IotService owns the session and features).
void registerIotApplet(embed::applet::Runtime& rt);

} // namespace cogitor::iot
