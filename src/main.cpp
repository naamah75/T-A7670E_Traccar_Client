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
    return (trackerSettings.usbProfile ? trackerSettings.usbIntervalSeconds : trackerSettings.intervalSeconds) * 1000UL;
#else
    return REPORT_LOCATION_RATE_SECOND * 1000UL;
#endif
}
const char* post_format =
    "deviceid=%s&lat=%.7f&lon=%.7f&timestamp=%04d-%02d-%02dT%02d:%02d:%02dZ&speed=%.2f&bearing=%.2f&altitude=%.2f&hdop=%.2f";

void light_sleep_delay(uint32_t ms, bool wakeForObservation = false)
{
#if defined(LILYGO_T_A7670)
    const uint32_t started = millis();
    uint32_t elapsed = 0;
    while (elapsed < ms && !(wakeForObservation && portalRequestPending())) {
        if (DEBUG_SKETCH || portalNeedsAwake()) {
            delay(min(ms - elapsed, static_cast<uint32_t>(25)));
        } else {
            esp_sleep_enable_timer_wakeup((ms - elapsed) * 1000ULL);
            if (esp_light_sleep_start() != ESP_OK) delay(25);
        }
        elapsed = millis() - started;
    }
#elif DEBUG_SKETCH
    delay(ms);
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
String read_modem_line(const char* command, const char* prefix, uint32_t timeout)
{
    modem.sendAT(command);
    String response;
    if (modem.waitResponse(timeout, response) != 1) return {};
    const int offset = response.indexOf(prefix);
    if (offset < 0) return {};
    const int start = offset + strlen(prefix);
    const int end = response.indexOf('\r', start);
    String line = end < 0 ? response.substring(start) : response.substring(start, end);
    line.trim();
    return line;
}

bool read_lte_cell(LteCell& cell)
{
    const String response = read_modem_line("+CPSI?", "+CPSI:", 9000);

    unsigned int mcc, mnc, tac;
    unsigned long cellId;
    int consumed = 0;
    // CPSI reports the TAC in hex and the serving cell ID in decimal.
    if (sscanf(response.c_str(), "LTE,Online,%3u-%3u,0x%x,%lu,%n",
               &mcc, &mnc, &tac, &cellId, &consumed) != 4 || consumed == 0 ||
        mcc < 100 || mcc > 999 || mnc > 999 || tac >= 0xffff ||
        cellId == 0 || cellId >= 0x0fffffffUL) {
        return false;
    }

    const int signal = modem.getSignalQuality();
    if (signal < 0 || signal > 31) return false;
    cell = {mcc, mnc, tac, cellId, -113 + signal * 2};
    return true;
}
#endif

#if defined(LILYGO_T_A7670)
uint16_t readBatteryMillivolts()
{
    constexpr unsigned samples = 8;
    uint32_t sum = 0;
    for (unsigned i = 0; i < samples; ++i) {
        sum += analogReadMilliVolts(BOARD_BAT_ADC_PIN);
    }
    // The board divides VBAT by two before the ESP32 ADC.
    const uint32_t voltage = (2 * sum + samples / 2) / samples;
#if DEBUG_SKETCH
    Serial.printf("Board VBAT reading: %lu mV\n", static_cast<unsigned long>(voltage));
#endif
    return voltage >= 2000 && voltage <= 4500 ? voltage : 0;
}

uint16_t readModemSupplyMillivolts()
{
    const String response = read_modem_line("+CBC", "+CBC:", 2000);
#if DEBUG_SKETCH
    Serial.printf("Modem CBC reading: %s\n", response.isEmpty() ? "unavailable" : response.c_str());
#endif
    unsigned state, level, millivolts;
    int consumed = 0;
    if (sscanf(response.c_str(), "%u,%u,%u%n", &state, &level, &millivolts, &consumed) == 3 &&
        consumed == static_cast<int>(response.length())) {
        return millivolts >= 2500 && millivolts <= 5500 ? millivolts : 0;
    }

    float value;
    if (sscanf(response.c_str(), "%f%n", &value, &consumed) != 1 || !isfinite(value)) return 0;
    const String unit = response.substring(consumed);
    if (unit == "V" || (unit.isEmpty() && value < 10)) value *= 1000;
    else if (unit != "mV" && !unit.isEmpty()) return 0;
    return value >= 2500 && value <= 5500 ? static_cast<uint16_t>(lroundf(value)) : 0;
}
#endif

bool post_report(const GPSInfo* info)
{
    char post_buffer[288];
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
        LteCell cell{};
        if (read_lte_cell(cell)) {
            snprintf(cellField, sizeof(cellField), "&cell=%u,%u,%u,%lu,%d",
                     cell.mcc, cell.mnc, cell.tac, cell.id, cell.signal);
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

#if defined(LILYGO_T_A7670)
    const uint16_t batteryMv = readBatteryMillivolts();
    const uint16_t supplyMv = readModemSupplyMillivolts();
    portalSetVoltages(batteryMv, supplyMv);
    char batteryField[20]{};
    char supplyField[20]{};
    if (batteryMv) snprintf(batteryField, sizeof(batteryField), "&battery=%.3f", batteryMv / 1000.0);
    if (supplyMv) snprintf(supplyField, sizeof(supplyField), "&power=%.3f", supplyMv / 1000.0);
    const size_t available = sizeof(post_buffer) - length;
    const int appended = snprintf(post_buffer + length, available, "%s%s", batteryField, supplyField);
    if (appended < 0 || static_cast<size_t>(appended) >= available) {
        portalLog("Traccar payload too long");
        return false;
    }
#endif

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

bool acquire_location(GPSInfo& info, bool& realFix)
{
    realFix = modem.getGPS_Ex(info) && info.isFix;
    if (realFix) {
        if (!gpsClockSet && setTrackerClock(info.year, info.month, info.day, info.hour,
                                             info.minute, info.second, 0)) {
            gpsClockSet = true;
            portalLog("Clock synchronized from GNSS");
        }
        portalLog("GNSS fix acquired", PortalStatus::Gnss);
#if defined(LILYGO_T_A7670)
        char fixTime[20];
        snprintf(fixTime, sizeof(fixTime), "%04d-%02d-%02d %02d:%02d:%02d",
                 info.year, info.month, info.day, info.hour, info.minute, info.second);
        const PortalGnssDetails details{info.isFix, info.gps_satellite_num, info.beidou_satellite_num,
                                       info.glonass_satellite_num, info.galileo_satellite_num,
                                       info.HDOP, info.PDOP, info.VDOP, info.altitude, info.speed};
        portalSetFix(info.latitude, info.longitude, info.year >= 2024 ? fixTime : "", details);
#endif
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
    light_sleep_delay(ms, true);
#else
    Serial.printf("Enter modem sleep mode,Will wake up in %u seconds\n", ms / 1000);
    pinMode(MODEM_DTR_PIN, OUTPUT);
    digitalWrite(MODEM_DTR_PIN, HIGH);
    if (!modem.sleepEnable(true)) {
        Serial.println("modem sleep failed!");
    } else {
        Serial.println("Modem enter sleep mode success!");
    }
    light_sleep_delay(ms, true);
    digitalWrite(MODEM_DTR_PIN, LOW);
    light_sleep_delay(500);
#endif
}

namespace {
constexpr uint8_t uploadFailuresBeforeReconnect = 3;
uint32_t heartbeatIntervalMs()
{
#if defined(LILYGO_T_A7670)
    return (trackerSettings.usbProfile ? trackerSettings.usbHeartbeatSeconds : trackerSettings.heartbeatSeconds) * 1000UL;
#else
    return 120000;
#endif
}

uint32_t noFixPollMs()
{
    return min(heartbeatIntervalMs(), static_cast<uint32_t>(15000));
}

#if defined(LILYGO_T_A7670)
GPSInfo lastSentFix{};
uint32_t lastSentFixMs = 0;
bool sentFix = false;
#endif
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

#if defined(LILYGO_T_A7670)
String queryGnssDiagnostics()
{
    const String power = read_modem_line("+CGNSSPWR?", "+CGNSSPWR:", 3000);
    const String info = read_modem_line("+CGNSSINFO", "+CGNSSINFO:", 3000);
    String result = "GNSS receiver: ";
    if (power == "1" || power.startsWith("1,")) {
        result += "on";
    } else if (power == "0" || power.startsWith("0,")) {
        result += "off";
    } else {
        result += "unavailable";
    }

    const int modeEnd = info.indexOf(',');
    const String mode = modeEnd < 0 ? info : info.substring(0, modeEnd);
    result += "\nCurrent fix: ";
    if (mode == "2") {
        result += "2D";
    } else if (mode == "3") {
        result += "3D";
    } else {
        result += info.isEmpty() ? "unavailable" : "no fix";
    }
    if (modeEnd >= 0 && mode != "2" && mode != "3") {
        const char* labels[] = {"GPS", "BeiDou", "GLONASS", "Galileo"};
        int start = modeEnd + 1;
        for (const char* label : labels) {
            if (start >= static_cast<int>(info.length())) break;
            const int end = info.indexOf(',', start);
            const String count = end < 0 ? info.substring(start) : info.substring(start, end);
            if (!count.isEmpty() && count.length() == strspn(count.c_str(), "0123456789")) {
                result += "\nSatellites reported (";
                result += label;
                result += "): ";
                result += count;
            }
            if (end < 0) break;
            start = end + 1;
        }
        result += "\nCGNSSINFO (raw): ";
        result += info;
    }
    return result;
}

void refreshRadioDiagnostics()
{
    if (!takeDiagnosticsRequest()) return;

    if (!modem.testAT(1000)) {
        finishDiagnostics("Modem is not responding.", "GNSS state unavailable.");
        return;
    }

    const String sim = read_modem_line("+CPIN?", "+CPIN:", 3000);
    const String operatorInfo = read_modem_line("+COPS?", "+COPS:", 3000);
    const String eps = read_modem_line("+CEREG?", "+CEREG:", 3000);
    const String cell = read_modem_line("+CPSI?", "+CPSI:", 9000);
    const int signal = modem.getSignalQuality();
    String result = "SIM status: ";
    result += sim.isEmpty() ? "unavailable" : sim.c_str();
    result += "\nOperator (COPS): ";
    result += operatorInfo.isEmpty() ? "unavailable" : operatorInfo.c_str();
    result += "\nLTE registration (CEREG): ";
    result += eps.isEmpty() ? "unavailable" : eps.c_str();
    result += "\nMobile data: ";
    result += mobileReady ? "active" : "not active";
    result += "\nSignal (CSQ): ";
    if (signal >= 0 && signal <= 31) {
        result += String(signal);
        result += "/31 (";
        if (signal == 0) result += "<= ";
        if (signal == 31) result += ">= ";
        result += String(-113 + 2 * signal);
        result += " dBm)";
    } else {
        result += "unavailable";
    }

    const char* labels[] = {"Radio mode", "Service state", "MCC-MNC", "TAC", "Cell ID",
                            "PCI", "Band", "EARFCN", "DL bandwidth", "UL bandwidth",
                            "RSRQ (raw)", "RSRP (raw)", "RSSI (raw)", "RSSNR (raw)"};
    if (cell.startsWith("LTE,")) {
        int start = 0;
        for (const char* label : labels) {
            const int comma = cell.indexOf(',', start);
            const String value = comma < 0 ? cell.substring(start) : cell.substring(start, comma);
            result += '\n';
            result += label;
            result += ": ";
            result += value.isEmpty() ? "unavailable" : value.c_str();
            if (comma < 0) break;
            start = comma + 1;
        }
    }
    result += "\nCPSI (raw): ";
    result += cell.isEmpty() ? "unavailable" : cell.c_str();
    const String gnss = queryGnssDiagnostics();
    finishDiagnostics(result.c_str(), gnss.c_str());
}
#endif

void waitForRecovery()
{
    light_sleep_delay(recoveryDelayMs, true);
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
    analogSetPinAttenuation(BOARD_BAT_ADC_PIN, ADC_11db);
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
#if defined(LILYGO_T_A7670)
    refreshRadioDiagnostics();
#endif
    if (!mobileReady) {
#if defined(LILYGO_T_A7670)
        if (takeObservationRequest() != ObservationMode::None) {
            finishObservation(nullptr, "Mobile data unavailable. Try again.");
        }
#endif
        waitForRecovery();
        return;
    }

    GPSInfo info{};
    bool realFix = false;
    const bool hasLocation = gnssReady && acquire_location(info, realFix);
#if defined(LILYGO_T_A7670)
    const ObservationMode observationMode = takeObservationRequest();
    if (observationMode != ObservationMode::None) {
        CellObservation observation{};
        observation.manualCoordinates = observationMode == ObservationMode::Manual;
        if (!observation.manualCoordinates &&
            (!realFix || !isfinite(info.latitude) || !isfinite(info.longitude) ||
             fabs(info.latitude) > 90 || fabs(info.longitude) > 180 || info.year < 2024)) {
            finishObservation(nullptr, "No real GPS fix. Move outdoors and try again.");
        } else if (!read_lte_cell(observation.cell)) {
            finishObservation(nullptr, "Serving LTE cell unavailable. Try again.");
        } else if (observation.manualCoordinates) {
            syncClockFromModem();
            const time_t now = time(nullptr);
            tm utc{};
            if (now >= minimumClockTime && gmtime_r(&now, &utc)) {
                strftime(observation.measuredAt, sizeof(observation.measuredAt), "%Y-%m-%d %H:%M:%S", &utc);
            }
            finishObservation(&observation, "LTE cell ready. Enter the measured coordinates.");
        } else {
            observation.latitude = info.latitude;
            observation.longitude = info.longitude;
            snprintf(observation.measuredAt, sizeof(observation.measuredAt),
                     "%04d-%02d-%02d %02d:%02d:%02d", info.year, info.month, info.day,
                     info.hour, info.minute, info.second);
            finishObservation(&observation, "GPS and LTE observation ready.");
        }
    }
#endif
    if (gnssReady && !hasLocation) {
        reportStatus("Waiting for GNSS fix", PortalStatus::Gnss);
    }
    if (!hasLocation && reportAttempted && millis() - lastReportAttemptMs < heartbeatIntervalMs()) {
        if (gnssReady) {
            modem_enter_sleep(noFixPollMs());
        } else {
            waitForRecovery();
        }
        return;
    }

#if defined(LILYGO_T_A7670)
    // Compare against the last accepted fix so small steps accumulate.
    const uint32_t sinceFix = millis() - lastSentFixMs;
    const uint32_t stationaryIntervalMs = (trackerSettings.usbProfile ? trackerSettings.usbStationarySeconds :
                                           trackerSettings.stationarySeconds) * 1000UL;
    if (realFix && sentFix && sinceFix < report_interval_ms()) {
        modem_enter_sleep(report_interval_ms() - sinceFix);
        return;
    }
    if (realFix && sentFix && sinceFix < stationaryIntervalMs) {
        constexpr double radians = 0.017453292519943295;
        const double dLat = (info.latitude - lastSentFix.latitude) * radians;
        const double dLon = remainder(info.longitude - lastSentFix.longitude, 360.0) * radians;
        const double x = dLon * cos((info.latitude + lastSentFix.latitude) * radians / 2);
        if (hypot(x, dLat) * 6371000 < 30) {
            const uint32_t remaining = stationaryIntervalMs - sinceFix;
            modem_enter_sleep(min(report_interval_ms(), remaining));
            return;
        }
    }
#endif
    Serial.println(hasLocation ? "GPS position ready, sending to Traccar..." : "Sending Traccar heartbeat without GNSS fix");
    const bool sent = post_report(hasLocation ? &info : nullptr);
    reportAttempted = true;
    lastReportAttemptMs = millis();
    if (sent) {
#if defined(LILYGO_T_A7670)
        if (realFix) {
            lastSentFix = info;
            lastSentFixMs = lastReportAttemptMs;
            sentFix = true;
        }
#endif
        uploadFailures = 0;
        recoveryDelayMs = firstRecoveryDelayMs;
        reportStatus(hasLocation ? "Traccar upload succeeded" : "Traccar heartbeat succeeded",
                     PortalStatus::UploadSuccess);
        modem_enter_sleep(hasLocation ? report_interval_ms() : noFixPollMs());
        return;
    }

    Serial.println(hasLocation ? "Traccar upload failed" : "Traccar heartbeat failed");
    if (++uploadFailures >= uploadFailuresBeforeReconnect) {
        uploadFailures = 0;
        mobileReady = false;
        reportStatus("Reconnecting mobile data after failed reports", PortalStatus::Mobile);
        waitForRecovery();
    } else {
        light_sleep_delay(hasLocation ? report_interval_ms() : noFixPollMs(), true);
    }
}
