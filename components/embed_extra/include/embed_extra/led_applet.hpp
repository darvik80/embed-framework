#pragma once

#include "embed_applet/runtime.hpp"

namespace embed {

/// Register the `led` and `garland` catalog rows (Services own the mechanics).
void registerLedApplets(applet::Runtime& rt);

} // namespace embed
