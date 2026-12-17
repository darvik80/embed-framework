#pragma once

#include "sdkconfig.h"

/// Compile-time applet / transport module flags (menuconfig → Embed Applets).
/// Disabled modules must not register factories, appear in reported.apps /
/// transport.available, or be selectable via transport.set.
/// reported.features = applets + optional rpc/uart (transports only in transport{}).
/// Cloud features of the `iot` applet live in cogitor_iot/iot_features.hpp.

#if defined(CONFIG_EMBED_APPLET_MQTT) && CONFIG_EMBED_APPLET_MQTT
#define EMBED_APPLET_HAS_MQTT 1
#else
#define EMBED_APPLET_HAS_MQTT 0
#endif

#if defined(CONFIG_EMBED_APPLET_COAP) && CONFIG_EMBED_APPLET_COAP
#define EMBED_APPLET_HAS_COAP 1
#else
#define EMBED_APPLET_HAS_COAP 0
#endif

#if defined(CONFIG_EMBED_APPLET_UART) && CONFIG_EMBED_APPLET_UART
#define EMBED_APPLET_HAS_UART 1
#else
#define EMBED_APPLET_HAS_UART 0
#endif

#if defined(CONFIG_EMBED_APPLET_RPC) && CONFIG_EMBED_APPLET_RPC
#define EMBED_APPLET_HAS_RPC 1
#else
#define EMBED_APPLET_HAS_RPC 0
#endif

#if defined(CONFIG_EMBED_LED_STRIP) && CONFIG_EMBED_LED_STRIP
#define EMBED_APPLET_HAS_LED 1
#else
#define EMBED_APPLET_HAS_LED 0
#endif

#if defined(CONFIG_EMBED_APPLET_LUA) && CONFIG_EMBED_APPLET_LUA
#define EMBED_APPLET_HAS_LUA 1
#else
#define EMBED_APPLET_HAS_LUA 0
#endif

#if defined(CONFIG_EMBED_APPLET_BLE) && CONFIG_EMBED_APPLET_BLE
#define EMBED_APPLET_HAS_BLE 1
#else
#define EMBED_APPLET_HAS_BLE 0
#endif

#if defined(CONFIG_EMBED_HTTP_DEMO) && CONFIG_EMBED_HTTP_DEMO
#define EMBED_APPLET_HAS_HTTP 1
#else
#define EMBED_APPLET_HAS_HTTP 0
#endif

#if !EMBED_APPLET_HAS_MQTT && !EMBED_APPLET_HAS_COAP
#error "At least one of EMBED_APPLET_MQTT / EMBED_APPLET_COAP must be enabled"
#endif
