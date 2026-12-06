#pragma once

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

struct lua_State;

namespace embed::lua {

enum class EvType : uint8_t { Timer = 1 };

struct Ev {
    EvType type = EvType::Timer;
    int ref = 0;
};

/// Queue for timer/RPC trampolines → lua task. Set before registerBindings.
void setEventQueue(QueueHandle_t q);

/// Register gpio / led / iot / log / every into global env. Call on lua task only.
void registerBindings(lua_State* L);

/// Tear down timers / RPC hooks registered by this VM.
void clearBindings(lua_State* L);

/// Run one queued event on lua task (Lua C API). Returns false if queue empty.
bool pollEvent(lua_State* L, TickType_t waitTicks);

} // namespace embed::lua
