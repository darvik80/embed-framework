#pragma once

#include "embed_applet/script_host.hpp"

struct lua_State;

namespace embed::script {

/// Push `embed` table (ABI v1) onto Lua stack and set as global.
void registerEmbedBindings(lua_State* L);

} // namespace embed::script
