#pragma once

#include <stdint.h>

struct TrackerSettings {
    char url[192];
    char deviceId[64];
    char apn[64];
    uint16_t intervalSeconds;
};

extern TrackerSettings trackerSettings;

void setupPortal();
bool portalNeedsAwake();
enum class PortalStatus { Event, Mobile, Gnss, UploadSuccess };

void portalLog(const char* message, PortalStatus status = PortalStatus::Event);
