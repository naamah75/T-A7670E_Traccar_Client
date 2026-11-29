#pragma once

#include <stdint.h>

struct TrackerSettings {
    char url[192];
    char deviceId[64];
    char apn[64];
    uint16_t intervalSeconds;
    uint16_t heartbeatSeconds;
    uint16_t stationarySeconds;
    uint16_t usbIntervalSeconds;
    uint16_t usbHeartbeatSeconds;
    uint16_t usbStationarySeconds;
    uint8_t usbProfile;
};

extern TrackerSettings trackerSettings;

struct LteCell {
    unsigned mcc;
    unsigned mnc;
    unsigned tac;
    unsigned long id;
    int signal;
};

enum class ObservationMode { None, Gps, Manual };

struct CellObservation {
    LteCell cell;
    bool manualCoordinates;
    double latitude;
    double longitude;
    char measuredAt[20];
};

struct PortalGnssDetails {
    int mode;
    int gpsSatellites;
    int beidouSatellites;
    int glonassSatellites;
    int galileoSatellites;
    float hdop;
    float pdop;
    float vdop;
    float altitude;
    float speedKnots;
};

void portalSetFix(double latitude, double longitude, const char* measuredAt, const PortalGnssDetails& details);
bool takeDiagnosticsRequest();
void finishDiagnostics(const char* radioText, const char* gnssText);
bool portalRequestPending();
ObservationMode takeObservationRequest();
void finishObservation(const CellObservation* observation, const char* message);
void portalSetVoltages(uint16_t batteryMv, uint16_t modemSupplyMv);
void setupPortal();
bool portalNeedsAwake();
enum class PortalStatus { Event, Mobile, Gnss, UploadSuccess };

void portalLog(const char* message, PortalStatus status = PortalStatus::Event);
