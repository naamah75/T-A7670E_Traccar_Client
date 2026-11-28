#pragma once

#define TRACCAR_DEVICE_ID "your-device-id"
#define TRACCAR_URL "http://your-traccar-host:port/"

#define NETWORK_APN "your-apn"
#define GSM_PIN ""

// Set to 1 only if your operator requires an IPv6 PDP context.
#define USE_IPV6_ACCESS_POINT 0

// Keep enabled while bringing up the official LilyGO baseline.
#define DEBUG_SKETCH 1
// Set to 1 to issue an additional AT query for the raw GNSS response after each fix.
#define DEBUG_GPS_RAW 0
// Uncomment to dump all AT commands from TinyGSM.
// #define DUMP_AT_COMMANDS 1

// Debug-only fallback when GPS has no fix.
#define DEBUG_USE_FAKE_GPS 0
#define DEBUG_FAKE_LAT 45.464200
#define DEBUG_FAKE_LON 9.190000
#define DEBUG_FAKE_SPEED 0.0
#define DEBUG_FAKE_COURSE 0.0
#define DEBUG_FAKE_ALTITUDE 120.0
