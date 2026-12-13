#pragma once

#include "embed_applet/runtime.hpp"

namespace embed {

/// Register the `lua` catalog row (LuaService owns the VM).
void registerLuaApplet(applet::Runtime& rt);

} // namespace embed
