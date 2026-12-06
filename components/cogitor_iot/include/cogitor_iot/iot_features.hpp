#pragma once

#include "sdkconfig.h"

/// Compile-time cloud features of the `iot` applet (menuconfig → Cogitor IoT).
/// Disabled = service not built; key absent from manifest.properties / config.

#if defined(CONFIG_COGITOR_IOT_NTP) && CONFIG_COGITOR_IOT_NTP
#define COGITOR_IOT_HAS_NTP 1
#else
#define COGITOR_IOT_HAS_NTP 0
#endif

#if defined(CONFIG_COGITOR_IOT_LOGS) && CONFIG_COGITOR_IOT_LOGS
#define COGITOR_IOT_HAS_LOGS 1
#else
#define COGITOR_IOT_HAS_LOGS 0
#endif

#if defined(CONFIG_COGITOR_IOT_METRICS) && CONFIG_COGITOR_IOT_METRICS
#define COGITOR_IOT_HAS_METRICS 1
#else
#define COGITOR_IOT_HAS_METRICS 0
#endif

#if defined(CONFIG_COGITOR_IOT_OTA) && CONFIG_COGITOR_IOT_OTA
#define COGITOR_IOT_HAS_OTA 1
#else
#define COGITOR_IOT_HAS_OTA 0
#endif

#if defined(CONFIG_COGITOR_IOT_ATTRS) && CONFIG_COGITOR_IOT_ATTRS
#define COGITOR_IOT_HAS_ATTRS 1
#else
#define COGITOR_IOT_HAS_ATTRS 0
#endif
