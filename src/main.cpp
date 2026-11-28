/**
 * PlatformIO port of the official LilyGO Traccar example for T-A7670E.
 */

#define TINY_GSM_RX_BUFFER 1024
#define REPORT_LOCATION_RATE_SECOND 20

#include <Arduino.h>
#include <cstring>
#include <cstdio>
#include <sys/time.h>

#include "utilities.h"
#include <TinyGsmClient.h>

#include "portal.h"

#if !defined(LILYGO_T_A7670)
void portalLog(const char*, PortalStatus) {}
#endif

#ifndef MODEM_DTR_PIN
#error "This board does not support modem sleep function"
#endif

#ifdef DUMP_AT_COMMANDS
#include <StreamDebugger.h>
StreamDebugger debugger(SerialAT, Serial);
TinyGsm modem(debugger);
#else
TinyGsm modem(SerialAT);
#endif

bool use_ipv6_access_point = USE_IPV6_ACCESS_POINT != 0;
#if defined(LILYGO_T_A7670)
const char* apn = trackerSettings.apn;
const char* client_id = trackerSettings.deviceId;
const char* request_url = trackerSettings.url;
#else
const char* apn = NETWORK_APN;
const char* client_id = TRACCAR_DEVICE_ID;
const char* request_url = TRACCAR_URL;
#endif

uint32_t report_interval_ms()
{
#if defined(LILYGO_T_A7670)
    return trackerSettings.intervalSeconds * 1000UL;
#else
    return REPORT_LOCATION_RATE_SECOND * 1000UL;
#endif
}
const char* post_format =
    "deviceid=%s&lat=%.7f&lon=%.7f&timestamp=%04d-%02d-%02dT%02d:%02d:%02dZ&speed=%.2f&bearing=%.2f&altitude=%.2f&hdop=%.2f";

void light_sleep_delay(uint32_t ms)
{
#if DEBUG_SKETCH
    delay(ms);
#elif defined(LILYGO_T_A7670)
    const uint32_t started = millis();
    uint32_t elapsed = 0;
    while (elapsed < ms) {
        if (portalNeedsAwake()) {
            delay(25);
        } else {
            esp_sleep_enable_timer_wakeup((ms - elapsed) * 1000ULL);
            if (esp_light_sleep_start() != ESP_OK) delay(25);
        }
        elapsed = millis() - started;
    }
#else
    esp_sleep_enable_timer_wakeup(ms * 1000ULL);
    esp_light_sleep_start();
#endif
}

void apply_fake_gps(GPSInfo& info)
{
    info.isFix = true;
    info.latitude = DEBUG_FAKE_LAT;
    info.longitude = DEBUG_FAKE_LON;
    info.speed = DEBUG_FAKE_SPEED;
    info.course = DEBUG_FAKE_COURSE;
    info.altitude = DEBUG_FAKE_ALTITUDE;
    info.HDOP = 99.0f;
    info.PDOP = 99.0f;
    info.VDOP = 99.0f;
    info.gps_satellite_num = 0;
    info.beidou_satellite_num = 0;
    info.glonass_satellite_num = 0;
    info.galileo_satellite_num = 0;
    info.year = 2026;
    info.month = 1;
    info.day = 1;
    info.hour = 0;
    info.minute = 0;
    info.second = 0;
    Serial.println("Using fake GPS position for debug");
}

void log_gps_info(const GPSInfo& info)
{
    Serial.println();
    Serial.print("FixMode:");
    Serial.println(info.isFix);
    Serial.print("Latitude:");
    Serial.println(info.latitude, 6);
    Serial.print("Longitude:");
    Serial.println(info.longitude, 6);
    Serial.print("Speed:");
    Serial.println(info.speed);
    Serial.print("Altitude:");
    Serial.println(info.altitude);
    Serial.println("Visible Satellites:");
    Serial.print(" GPS Satellites:");
    Serial.println(info.gps_satellite_num);
    Serial.print(" BEIDOU Satellites:");
    Serial.println(info.beidou_satellite_num);
    Serial.print(" GLONASS Satellites:");
    Serial.println(info.glonass_satellite_num);
    Serial.print(" GALILEO Satellites:");
    Serial.println(info.galileo_satellite_num);
    Serial.println("Date Time:");
    Serial.print("Year:");
    Serial.print(info.year);
    Serial.print(" Month:");
    Serial.print(info.month);
    Serial.print(" Day:");
    Serial.println(info.day);
    Serial.print("Hour:");
    Serial.print(info.hour);
    Serial.print(" Minute:");
    Serial.print(info.minute);
    Serial.print(" Second:");
    Serial.println(info.second);
    Serial.print("Course:");
    Serial.println(info.course);
    Serial.print("PDOP:");
    Serial.println(info.PDOP);
    Serial.print("HDOP:");
    Serial.println(info.HDOP);
    Serial.print("VDOP:");
    Serial.println(info.VDOP);
#if DEBUG_GPS_RAW
    Serial.print("GPS/GNSS Based Location String:");
    Serial.println(modem.getGPSraw());
#endif
}

namespace {
constexpr time_t minimumClockTime = 1704067200;  // 2024-01-01 UTC
bool gpsClockSet = false;

bool leapYear(int year)
{
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

bool setTrackerClock(int year, int month, int day, int hour, int minute, int second,
                     int offsetSeconds)
{
    if (year < 2024 || year > 2099 || month < 1 || month > 12 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }
    const int monthDays[] = {31, leapYear(year) ? 29 : 28, 31, 30, 31, 30,
                             31, 31, 30, 31, 30, 31};
    if (day < 1 || day > monthDays[month - 1]) return false;

    int days = day - 1;
    for (int y = 1970; y < year; ++y) days += leapYear(y) ? 366 : 365;
    for (int m = 1; m < month; ++m) days += monthDays[m - 1];

    const int64_t utc = days * 86400LL + hour * 3600 + minute * 60 + second - offsetSeconds;
    const time_t timestamp = static_cast<time_t>(utc);
    if (timestamp < minimumClockTime || timestamp != utc) return false;
    const timeval clockTime{timestamp, 0};
    return settimeofday(&clockTime, nullptr) == 0;
}

#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608)
void syncClockFromModem()
{
    if (time(nullptr) >= minimumClockTime) return;

    modem.sendAT("+CCLK?");
    String response;
    if (modem.waitResponse(3000UL, response) != 1) return;
    const int prefix = response.indexOf("+CCLK:");
    if (prefix < 0) return;

    int year, month, day, hour, minute, second, quarters;
    char sign;
    int consumed = 0;
    // CCLK reports local time with the UTC offset in quarters of an hour.
    if (sscanf(response.c_str() + prefix, "+CCLK: \"%2d/%2d/%2d,%2d:%2d:%2d%c%2d\"%n",
               &year, &month, &day, &hour, &minute, &second, &sign, &quarters, &consumed) != 8 ||
        consumed == 0 || year < 0 || (sign != '+' && sign != '-') ||
        quarters < 0 || quarters > (sign == '+' ? 56 : 48)) {
        return;
    }
    const int utcOffset = (sign == '-' ? -quarters : quarters) * 15 * 60;
    if (setTrackerClock(2000 + year, month, day, hour, minute, second, utcOffset)) {
        Serial.println("Clock synchronized from modem");
        portalLog("Clock synchronized from modem");
    }
}
#endif
}  // namespace

#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608)
bool read_lte_cell(char* field, size_t capacity)
{
    modem.sendAT("+CPSI?");
    String response;
    if (modem.waitResponse(9000UL, response) != 1) return false;

    const int prefix = response.indexOf("+CPSI:");
    if (prefix < 0) return false;

    unsigned int mcc, mnc, tac;
    unsigned long cellId;
    int consumed = 0;
    // CPSI reports the TAC in hex and the serving cell ID in decimal.
    if (sscanf(response.c_str() + prefix, "+CPSI: LTE,Online,%3u-%3u,0x%x,%lu,%n",
               &mcc, &mnc, &tac, &cellId, &consumed) != 4 || consumed == 0 ||
        mcc < 100 || mcc > 999 || mnc > 999 || tac >= 0xffff ||
        cellId == 0 || cellId >= 0x0fffffffUL) {
        return false;
    }

    const int signal = modem.getSignalQuality();
    if (signal < 0 || signal > 31) return false;
    const int length = snprintf(field, capacity, "&cell=%u,%u,%u,%lu,%d",
                                mcc, mnc, tac, cellId, -113 + signal * 2);
    return length > 0 && static_cast<size_t>(length) < capacity;
}
#endif

bool post_report(const GPSInfo* info)
{
    char post_buffer[256];
    int length;
    if (info) {
        length = snprintf(post_buffer, sizeof(post_buffer), post_format, client_id,
                          info->latitude, info->longitude, info->year, info->month, info->day,
                          info->hour, info->minute, info->second, info->speed, info->course,
                          info->altitude, info->HDOP);
    } else {
        char cellField[48]{};
        char timeField[32]{};
#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608)
        syncClockFromModem();
        if (read_lte_cell(cellField, sizeof(cellField))) {
            Serial.println("Heartbeat includes serving LTE cell");
            portalLog("Heartbeat includes serving LTE cell");
        } else {
            cellField[0] = '\0';
            portalLog("Serving LTE cell unavailable");
        }
#endif
        const time_t now = time(nullptr);
        if (now >= minimumClockTime) {
            snprintf(timeField, sizeof(timeField), "&timestamp=%lld", static_cast<long long>(now) * 1000);
        }
        length = snprintf(post_buffer, sizeof(post_buffer), "deviceid=%s&valid=false&heartbeat=true%s%s",
                          client_id, cellField, timeField);
    }
    if (length < 0 || static_cast<size_t>(length) >= sizeof(post_buffer)) {
        portalLog("Traccar payload too long");
        return false;
    }

    Serial.print("Request url:");
    Serial.println(request_url);
    Serial.print("Post body  :");
    Serial.println(post_buffer);

    if (!modem.https_begin()) {
        Serial.println("HTTP init failed");
        portalLog("HTTP initialization failed");
        return false;
    }

    modem.https_set_timeout(static_cast<uint8_t>(30));
    modem.https_set_content_type("application/x-www-form-urlencoded");
    modem.https_set_user_agent("TinyGSM/LilyGo-A76XX");

    if (!modem.https_set_url(request_url)) {
        Serial.println("Failed to set URL");
        portalLog("Modem rejected the Traccar URL");
        modem.https_end();
        return false;
    }

    int httpCode = modem.https_post(post_buffer);
    Serial.print("HTTP code  :");
    Serial.println(httpCode);
    char event[48];
    snprintf(event, sizeof(event), "Traccar HTTP result: %d", httpCode);
    portalLog(event);
    modem.https_end();
    return httpCode == 200;
}

bool acquire_location(GPSInfo& info)
{
    bool ok = modem.getGPS_Ex(info);
    if (ok) {
        if (!gpsClockSet && setTrackerClock(info.year, info.month, info.day, info.hour,
                                             info.minute, info.second, 0)) {
            gpsClockSet = true;
            portalLog("Clock synchronized from GNSS");
        }
        portalLog("GNSS fix acquired", PortalStatus::Gnss);
        log_gps_info(info);
        return true;
    }

#if DEBUG_USE_FAKE_GPS
    apply_fake_gps(info);
    portalLog("Using simulated GNSS fix", PortalStatus::Gnss);
    log_gps_info(info);
    return true;
#else
    return false;
#endif
}

void modem_enter_sleep(uint32_t ms)
{
#if DEBUG_SKETCH
    Serial.printf("DEBUG_SKETCH active, skipping modem sleep for %u seconds\n", ms / 1000);
    delay(ms);
#else
    Serial.printf("Enter modem sleep mode,Will wake up in %u seconds\n", ms / 1000);
    pinMode(MODEM_DTR_PIN, OUTPUT);
    digitalWrite(MODEM_DTR_PIN, HIGH);
    if (!modem.sleepEnable(true)) {
        Serial.println("modem sleep failed!");
    } else {
        Serial.println("Modem enter sleep mode success!");
    }
    light_sleep_delay(ms);
    digitalWrite(MODEM_DTR_PIN, LOW);
    light_sleep_delay(500);
#endif
}

namespace {
constexpr uint8_t uploadFailuresBeforeReconnect = 3;
constexpr uint32_t heartbeatIntervalMs = 120000;
bool reportAttempted = false;
uint32_t lastReportAttemptMs = 0;
constexpr uint32_t firstRecoveryDelayMs = 5000;
constexpr uint32_t maxRecoveryDelayMs = 60000;
bool modemReady = false;
bool mobileReady = false;
bool gnssReady = false;
bool pinAttempted = false;
uint8_t uploadFailures = 0;
uint32_t recoveryDelayMs = firstRecoveryDelayMs;

void reportStatus(const char* message, PortalStatus status)
{
    Serial.println(message);
    portalLog(message, status);
}

void waitForRecovery()
{
    light_sleep_delay(recoveryDelayMs);
    recoveryDelayMs = min(recoveryDelayMs * 2, maxRecoveryDelayMs);
}

bool initializeModem()
{
    if (!modem.testAT(1000)) {
        reportStatus("Starting modem", PortalStatus::Mobile);
        digitalWrite(BOARD_PWRKEY_PIN, HIGH);
        delay(MODEM_POWERON_PULSE_WIDTH_MS);
        digitalWrite(BOARD_PWRKEY_PIN, LOW);
        if (!modem.testAT(10000)) {
            reportStatus("Modem is not responding", PortalStatus::Mobile);
            return false;
        }
    }

    const SimStatus sim = modem.getSimStatus();
    if (sim != SIM_READY) {
        if (sim == SIM_LOCKED && !pinAttempted && strlen(GSM_PIN) > 0) {
            pinAttempted = true;
            modem.simUnlock(GSM_PIN);
        }
        reportStatus(sim == SIM_LOCKED ? "Waiting for SIM unlock" : "SIM not ready",
                     PortalStatus::Mobile);
        return false;
    }
    pinAttempted = false;

#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608)
    modem.sendAT("+CTZU=1");
    if (modem.waitResponse(9000UL) != 1) portalLog("Modem network time update unavailable");
#endif

#ifdef TINY_GSM_MODEM_HAS_NETWORK_MODE
    if (!modem.setNetworkMode(MODEM_NETWORK_AUTO)) {
        Serial.println("Set network mode failed!");
    }
    Serial.print("Current network mode : ");
    Serial.println(modem.getNetworkModeString());
#endif

#ifdef TINY_GSM_MODEM_HAS_PREFERRED_MODE
    if (!modem.setPreferredMode(MODEM_PREFERRED_CATM_NBIOT)) {
        Serial.println("Set network preferred failed!");
    }
    Serial.print("Current preferred mode : ");
    Serial.println(modem.getPreferredModeString());
#endif

    Serial.printf("Set network apn : %s\n", apn);
    if (!modem.setNetworkAPN(apn)) {
        portalLog("Modem rejected the APN");
        Serial.println("Set network apn error !");
    }


    return true;
}

bool activateMobileData()
{
#if defined(LILYGO_T_A7670)
    if (!use_ipv6_access_point) {
        modem.setNetworkDeactivate();
        if (!modem.setNetworkAPN(apn)) return false;

        // Select PDP context 1 through the socket profile. Some A7670E
        // firmware rejects the additional CIPCFG CID selector.
        modem.sendAT("+CSOCKSETPN=1,1");
        if (modem.waitResponse() != 1) return false;

        modem.sendAT("+NETOPEN");
        const int result = modem.waitResponse(30000L, "+NETOPEN: 0\r\n",
                                              "+IP ERROR: Network is already opened", "\r\nERROR\r\n");
        return result == 1 || result == 2;
    }
#endif
    return modem.setNetworkActive(apn, use_ipv6_access_point);
}

bool connectMobileData()
{
    const RegStatus status = modem.getRegistrationStatus();
    if (status != REG_OK_HOME && status != REG_OK_ROAMING) {
        reportStatus(status == REG_DENIED ? "Mobile registration denied" : "Waiting for mobile registration",
                     PortalStatus::Mobile);
        return false;
    }
    if (!activateMobileData()) {
        reportStatus("Mobile data activation failed", PortalStatus::Mobile);
        return false;
    }
    reportStatus(status == REG_OK_ROAMING ? "Mobile data active (roaming)" : "Mobile data active",
                 PortalStatus::Mobile);
    return true;
}

bool initializeGnss()
{
    if (!modem.enableGPS(MODEM_GPS_ENABLE_GPIO, MODEM_GPS_ENABLE_LEVEL)) {
        reportStatus("GNSS could not start", PortalStatus::Gnss);
        return false;
    }
    reportStatus("GNSS enabled", PortalStatus::Gnss);
    modem.setGPSBaud(115200);

#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608)
    modem.setGPSMode(GNSS_MODE_GPS_BDS_GALILEO_SBAS_QZSS);
#endif

#if defined(TINY_GSM_MODEM_A7670) || defined(TINY_GSM_MODEM_A7608) || defined(TINY_GSM_MODEM_SIM7600) || defined(TINY_GSM_MODEM_SIM7670G)
    Serial.print("GPS acceleration is enable");
    if (!modem.enableAGPS()) {
        Serial.println(" failed !!!");
    } else {
        Serial.println(" success!!!");
    }
#endif
    return true;
}
}  // namespace

void setup()
{
    Serial.begin(115200);
    Serial.println("Start Official Traccar Baseline");
#if defined(LILYGO_T_A7670)
    setupPortal();
#endif

    SerialAT.begin(115200, SERIAL_8N1, MODEM_RX_PIN, MODEM_TX_PIN);

#ifdef BOARD_POWERON_PIN
    pinMode(BOARD_POWERON_PIN, OUTPUT);
    digitalWrite(BOARD_POWERON_PIN, HIGH);
    gpio_hold_en((gpio_num_t)BOARD_POWERON_PIN);
    gpio_deep_sleep_hold_en();
#endif

#ifdef MODEM_RESET_PIN
    pinMode(MODEM_RESET_PIN, OUTPUT);
    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);
    delay(100);
    digitalWrite(MODEM_RESET_PIN, MODEM_RESET_LEVEL);
    delay(2600);
    digitalWrite(MODEM_RESET_PIN, !MODEM_RESET_LEVEL);
    gpio_hold_en((gpio_num_t)MODEM_RESET_PIN);
    gpio_deep_sleep_hold_en();
#endif

    pinMode(MODEM_DTR_PIN, OUTPUT);
    digitalWrite(MODEM_DTR_PIN, LOW);

    pinMode(BOARD_PWRKEY_PIN, OUTPUT);
    digitalWrite(BOARD_PWRKEY_PIN, LOW);
}

void loop()
{
    if (modemReady && !modem.testAT(3000)) {
        reportStatus("Lost modem connection", PortalStatus::Mobile);
        reportStatus("Waiting for GNSS initialization", PortalStatus::Gnss);
        modemReady = mobileReady = gnssReady = false;
        uploadFailures = 0;
    }

    if (!modemReady) modemReady = initializeModem();
    if (modemReady && !mobileReady) mobileReady = connectMobileData();
    if (mobileReady && !gnssReady) gnssReady = initializeGnss();
    if (!mobileReady) {
        waitForRecovery();
        return;
    }

    GPSInfo info{};
    const bool hasLocation = gnssReady && acquire_location(info);
    if (gnssReady && !hasLocation) {
        reportStatus("Waiting for GNSS fix", PortalStatus::Gnss);
    }
    if (!hasLocation && reportAttempted && millis() - lastReportAttemptMs < heartbeatIntervalMs) {
        if (gnssReady) {
            modem_enter_sleep(15000);
        } else {
            waitForRecovery();
        }
        return;
    }

    Serial.println(hasLocation ? "GPS position ready, sending to Traccar..." : "Sending Traccar heartbeat without GNSS fix");
    const bool sent = post_report(hasLocation ? &info : nullptr);
    reportAttempted = true;
    lastReportAttemptMs = millis();
    if (sent) {
        uploadFailures = 0;
        recoveryDelayMs = firstRecoveryDelayMs;
        reportStatus(hasLocation ? "Traccar upload succeeded" : "Traccar heartbeat succeeded",
                     PortalStatus::UploadSuccess);
        modem_enter_sleep(hasLocation ? report_interval_ms() : 15000);
        return;
    }

    Serial.println(hasLocation ? "Traccar upload failed" : "Traccar heartbeat failed");
    if (++uploadFailures >= uploadFailuresBeforeReconnect) {
        uploadFailures = 0;
        mobileReady = false;
        reportStatus("Reconnecting mobile data after failed reports", PortalStatus::Mobile);
        waitForRecovery();
    } else {
        light_sleep_delay(hasLocation ? report_interval_ms() : 15000);
    }
}
