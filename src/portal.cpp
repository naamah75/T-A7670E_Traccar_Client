#include "utilities.h"

#if defined(LILYGO_T_A7670)
#include "portal.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <atomic>
#include <ctime>
#include <cstddef>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>

TrackerSettings trackerSettings = {TRACCAR_URL, TRACCAR_DEVICE_ID, NETWORK_APN, 20, 120, 300, 10, 60, 60, 0};

namespace {
constexpr gpio_num_t buttonPin = GPIO_NUM_0;
constexpr uint32_t idleTimeout = 5 * 60 * 1000;
constexpr size_t logCapacity = 32;
constexpr time_t minimumClockTime = 1704067200;  // 2024-01-01 UTC

struct Event {
    uint32_t seconds;
    time_t timestamp;
    char message[80];
};

Event events[logCapacity];
size_t nextEvent = 0;
size_t eventCount = 0;
Event mobileStatus{0, 0, "Waiting for modem"};
Event gnssStatus{0, 0, "Waiting for GNSS initialization"};
Event lastUpload{0, 0, "No successful upload this boot"};
SemaphoreHandle_t logMutex;
std::atomic<bool> active{false};
WebServer server(80);
struct WifiSettings {
    char ssid[33];
    char password[64];
    char portalPassword[64];
};

WifiSettings wifiSettings{};
std::atomic<bool> stationInUse{false};
bool scanning = false;
bool connectAfterScan = false;
struct NearbyNetwork { String ssid; int32_t rssi; };
constexpr size_t maxNearbyNetworks = 24;
NearbyNetwork nearbyNetworks[maxNearbyNetworks];
size_t nearbyCount = 0;
const char* scanMessage = "No scan performed.";
struct PortalFix { bool valid; double latitude; double longitude; char time[20]; PortalGnssDetails details; };
PortalFix latestFix{};
uint16_t batteryMillivolts = 0;
uint16_t modemSupplyMillivolts = 0;
std::atomic<bool> radioDiagnosticsRequested{false};
bool radioDiagnosticsBusy = false;
uint32_t radioDiagnosticsUpdated = 0;
char radioDiagnostics[800] = "No modem diagnostics collected yet.";
char gnssSearchDetails[320] = "Read modem diagnostics to check the GNSS receiver.";
const uint8_t portalIcon[] PROGMEM = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x20,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x73, 0x7a, 0x7a, 0xf4, 0x00, 0x00, 0x00,
    0x75, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0xed, 0xd5, 0xbb, 0x0d, 0xc0,
    0x20, 0x0c, 0x04, 0x50, 0x66, 0xc8, 0x00, 0x99, 0x20, 0x0b, 0x67, 0xc1,
    0xac, 0x61, 0xda, 0x14, 0x76, 0x82, 0x3f, 0x08, 0x9d, 0xb8, 0xc2, 0x9d,
    0x75, 0xf7, 0x0a, 0x84, 0xdb, 0x71, 0x5e, 0xb2, 0x72, 0x1a, 0x01, 0x04,
    0x40, 0x02, 0xee, 0x47, 0xd4, 0x99, 0x0e, 0xb0, 0x8a, 0x33, 0x90, 0x61,
    0xc0, 0x68, 0xb9, 0x17, 0x81, 0x01, 0xf8, 0x2b, 0xc9, 0x20, 0xc2, 0x80,
    0xc8, 0x4e, 0x19, 0x20, 0xbb, 0x47, 0x00, 0xde, 0x1b, 0xb0, 0x0a, 0xf6,
    0xf9, 0x07, 0xbc, 0x08, 0x4f, 0xa6, 0xfb, 0x18, 0x55, 0x96, 0x63, 0x02,
    0xbe, 0x10, 0x91, 0x2c, 0x4c, 0x80, 0x86, 0x88, 0xe6, 0xe0, 0x02, 0xde,
    0x88, 0x4c, 0x06, 0x36, 0xa0, 0x62, 0x08, 0x20, 0xa0, 0x03, 0xf2, 0x99,
    0xd6, 0xef, 0x00, 0x74, 0x42, 0x8d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
    0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
bool joining = false;
bool stationConnected = false;
uint32_t scanStartedAt = 0;
uint32_t joinStartedAt = 0;
uint32_t stationConnectedAt = 0;
char formToken[17];
uint32_t lastActivity;
bool restartRequested = false;
std::atomic<ObservationMode> obsRequested{ObservationMode::None};
bool obsReady = false;
bool obsBusy = false;
CellObservation cellObservation{};
const char* observationMessage = "No observation captured.";
constexpr size_t originalSettingsSize = offsetof(TrackerSettings, heartbeatSeconds);
constexpr size_t intervalSettingsSize = offsetof(TrackerSettings, usbIntervalSeconds);

bool validSettings(const TrackerSettings& settings)
{
    const String url(settings.url);
    const bool https = url.startsWith("https://");
    if (!https && !url.startsWith("http://")) return false;
    const int hostStart = https ? 8 : 7;
    if (url.length() <= hostStart || strchr("/?#", url[hostStart])) return false;
    for (const unsigned char ch : url) {
        if (ch <= 32 || ch >= 127 || strchr("\"\\<>", ch)) return false;
    }

    for (const unsigned char ch : String(settings.deviceId)) {
        if (!(isalnum(ch) || strchr("-_.~", ch))) return false;
    }
    for (const unsigned char ch : String(settings.apn)) {
        if (!(isalnum(ch) || strchr("-_.", ch))) return false;
    }
    return settings.deviceId[0] && settings.apn[0] &&
           settings.intervalSeconds >= 5 && settings.intervalSeconds <= 3600 &&
           settings.heartbeatSeconds >= 5 && settings.heartbeatSeconds <= 3600 &&
           settings.stationarySeconds >= settings.intervalSeconds && settings.stationarySeconds <= 3600 &&
           settings.usbIntervalSeconds >= 5 && settings.usbIntervalSeconds <= 3600 &&
           settings.usbHeartbeatSeconds >= 5 && settings.usbHeartbeatSeconds <= 3600 &&
           settings.usbStationarySeconds >= settings.usbIntervalSeconds && settings.usbStationarySeconds <= 3600 &&
           settings.usbProfile <= 1;
}

bool readField(const char* name, char* value, size_t capacity)
{
    const String input = server.arg(name);
    if (input.isEmpty() || input.length() >= capacity ||
        strlen(input.c_str()) != input.length()) return false;
    input.toCharArray(value, capacity);
    return true;
}

String escapeHtml(const char* text)
{
    String escaped(text);
    escaped.replace("&", "&amp;");
    escaped.replace("<", "&lt;");
    escaped.replace(">", "&gt;");
    escaped.replace("\"", "&quot;");
    escaped.replace("'", "&#39;");
    return escaped;
}

String recentEvents()
{
    Event snapshot[logCapacity];
    xSemaphoreTake(logMutex, portMAX_DELAY);
    const size_t count = eventCount;
    const size_t first = (nextEvent + logCapacity - count) % logCapacity;
    for (size_t i = 0; i < count; ++i) snapshot[i] = events[(first + i) % logCapacity];
    xSemaphoreGive(logMutex);

    String result;
    result.reserve(count * 96);
    for (size_t i = 0; i < count; ++i) {
        char utc[25];
        tm brokenDown{};
        if (snapshot[i].timestamp >= minimumClockTime &&
            gmtime_r(&snapshot[i].timestamp, &brokenDown) &&
            strftime(utc, sizeof(utc), "%Y-%m-%d %H:%M:%S UTC", &brokenDown)) {
            result += utc;
            result += "  ";
        } else {
            result += String(snapshot[i].seconds);
            result += " s since boot  ";
        }
        result += snapshot[i].message;
        result += '\n';
    }
    return result;
}

String currentStatus()
{
    xSemaphoreTake(logMutex, portMAX_DELAY);
    const Event mobile = mobileStatus;
    const Event gnss = gnssStatus;
    const Event upload = lastUpload;
    const uint16_t batteryMv = batteryMillivolts;
    const uint16_t supplyMv = modemSupplyMillivolts;
    const PortalFix fix = latestFix;
    xSemaphoreGive(logMutex);

    String status = "<p>Reporting profile: ";
    status += trackerSettings.usbProfile ? "USB" : "Battery";
    status += "<br>Battery (VBAT): ";
    status += batteryMv ? String(batteryMv / 1000.0, 3) + " V" : "unavailable";
    status += "<br>Modem supply: ";
    status += supplyMv ? String(supplyMv / 1000.0, 3) + " V" : "unavailable";
    status += "<br>Mobile: ";
    status += escapeHtml(mobile.message);
    status += "<br>GNSS: ";
    status += escapeHtml(gnss.message);
    status += "<br>Traccar: ";
    status += escapeHtml(upload.message);
    if (upload.seconds > 0) {
        status += " at ";
        status += String(upload.seconds);
        status += " s since boot";
    }
    status += "</p>";
    if (fix.valid) {
        status += "<h3>Last GPS fix</h3><p>";
        status += String(fix.latitude, 7);
        status += ", ";
        status += String(fix.longitude, 7);
        if (fix.time[0]) {
            status += "<br>";
            status += fix.time;
            status += " UTC";
        }
        status += "</p>";
    } else {
        status += "<p>No real GPS fix recorded since boot.</p>";
    }
    return status;
}

void appendNumberField(String& html, const char* name, const String& value)
{
    html += "<input type=hidden name='";
    html += name;
    html += "' value='";
    html += value;
    html += "'>";
}

String observationForm(const CellObservation& observation)
{
    String html = "<p>Cell ";
    html += String(observation.cell.id);
    if (observation.measuredAt[0]) {
        html += " &middot; ";
        html += observation.measuredAt;
        html += " UTC";
    }
    if (!observation.manualCoordinates) {
        html += "<br>GPS: ";
        html += String(observation.latitude, 7);
        html += ", ";
        html += String(observation.longitude, 7);
    }
    html += "</p><form method=post action='https://opencellid.org/measure/add' "
            "target='_blank' rel='noopener noreferrer' autocomplete=off>";
    if (observation.manualCoordinates) {
        html += "<p>Use the measured position of the tracker when it observed this LTE cell.</p>"
                "<label>Latitude<input required name=lat type=number min=-90 max=90 step=any></label>"
                "<label>Longitude<input required name=lon type=number min=-180 max=180 step=any></label>";
    } else {
        appendNumberField(html, "lat", String(observation.latitude, 7));
        appendNumberField(html, "lon", String(observation.longitude, 7));
    }
    appendNumberField(html, "mcc", String(observation.cell.mcc));
    appendNumberField(html, "mnc", String(observation.cell.mnc));
    appendNumberField(html, "tac", String(observation.cell.tac));
    appendNumberField(html, "cellid", String(observation.cell.id));
    appendNumberField(html, "signal", String(observation.cell.signal));
    if (observation.measuredAt[0]) appendNumberField(html, "measured_at", observation.measuredAt);
    appendNumberField(html, "act", "LTE");
    html += "<label>OpenCelliD Access Token<input required type=password name=key></label>"
            "<button>Send to OpenCelliD</button></form>";
    return html;
}

bool readInterval(const char* name, uint16_t& seconds)
{
    const String input = server.arg(name);
    if (input.isEmpty() || input.length() > 4 ||
        input.length() != strspn(input.c_str(), "0123456789")) return false;
    seconds = input.toInt();
    return true;
}

bool onHotspot()
{
    return active.load() && server.client().localIP() == WiFi.softAPIP();
}

bool authorizePortal()
{
    if (onHotspot()) return true;
    if (stationConnected && server.authenticate("traccar", wifiSettings.portalPassword)) return true;
    server.requestAuthentication(BASIC_AUTH, "Traccar portal");
    return false;
}

void saveWifi()
{
    if (!onHotspot() || server.arg("token") != formToken) {
        server.send(403, "text/plain", "Connect to the tracker hotspot to change Wi-Fi settings.");
        return;
    }
    lastActivity = millis();
    const String ssid = server.arg("wifiSsid");
    const String password = server.arg("wifiPassword");
    const String portalPassword = server.arg("lanPassword");
    WifiSettings candidate{};
    if (ssid.length() >= sizeof(candidate.ssid) || password.length() >= sizeof(candidate.password) ||
        portalPassword.length() >= sizeof(candidate.portalPassword) ||
        strlen(ssid.c_str()) != ssid.length() || strlen(password.c_str()) != password.length() ||
        strlen(portalPassword.c_str()) != portalPassword.length() ||
        (!ssid.isEmpty() && ((!password.isEmpty() && password.length() < 8) ||
                            portalPassword.length() < 12))) {
        server.send(400, "text/plain", "Enter an SSID up to 32 bytes, a Wi-Fi password of 8-63 bytes if required, and a LAN password of at least 12 bytes.");
        return;
    }
    if (!ssid.isEmpty()) {
        ssid.toCharArray(candidate.ssid, sizeof(candidate.ssid));
        password.toCharArray(candidate.password, sizeof(candidate.password));
        portalPassword.toCharArray(candidate.portalPassword, sizeof(candidate.portalPassword));
    }
    Preferences preferences;
    if (!preferences.begin("tracker", false) ||
        preferences.putBytes("wifi-v1", &candidate, sizeof(candidate)) != sizeof(candidate)) {
        server.send(500, "text/plain", "Could not save Wi-Fi settings.");
        return;
    }
    server.send(200, "text/plain", "Wi-Fi settings saved. The tracker is restarting.");
    restartRequested = true;
}

void startStationScan(bool listNetworks = false)
{
    if (scanning || joining || (!listNetworks && (!wifiSettings.ssid[0] || stationConnected))) return;
    connectAfterScan = wifiSettings.ssid[0] && !stationConnected;
    stationInUse.store(true);
    WiFi.enableSTA(true);
    scanStartedAt = millis();
    scanning = true;
    scanMessage = "Scanning. Refresh to see the networks.";
    WiFi.scanNetworks(true, true);
    portalLog("Scanning for Wi-Fi networks");
}

void stopStation(const char* reason)
{
    WiFi.scanDelete();
    WiFi.disconnect(true);
    scanning = joining = stationConnected = false;
    stationInUse.store(false);
    portalLog(reason);
}

void serviceStation()
{
    if (scanning) {
        const int count = WiFi.scanComplete();
        if (count == WIFI_SCAN_RUNNING && millis() - scanStartedAt < 15000) return;
        nearbyCount = 0;
        bool found = false;
        for (int i = 0; i < count; ++i) {
            const String ssid = WiFi.SSID(i);
            if (ssid.isEmpty()) continue;
            if (ssid == wifiSettings.ssid) found = true;
            size_t index = 0;
            while (index < nearbyCount && nearbyNetworks[index].ssid != ssid) ++index;
            if (index == maxNearbyNetworks) continue;
            const int32_t rssi = WiFi.RSSI(i);
            if (index == nearbyCount) {
                nearbyNetworks[nearbyCount++] = {ssid, rssi};
            } else if (rssi > nearbyNetworks[index].rssi) {
                nearbyNetworks[index].rssi = rssi;
            }
        }
        scanMessage = count < 0 ? "Scan failed." :
                      nearbyCount ? "Select a network or enter the SSID manually." : "No visible networks found.";
        WiFi.scanDelete();
        scanning = false;
        if (connectAfterScan && found) {
            joining = true;
            WiFi.begin(wifiSettings.ssid, wifiSettings.password[0] ? wifiSettings.password : nullptr);
            joinStartedAt = millis();
        } else if (!stationConnected) {
            stopStation(connectAfterScan ? "Configured Wi-Fi network not found" : "Wi-Fi scan finished");
            return;
        }
    }
    const bool connected = WiFi.status() == WL_CONNECTED;
    if (joining && connected) {
        joining = false;
        stationConnected = true;
        stationConnectedAt = millis();
        const String address = WiFi.localIP().toString();
        Serial.printf("Wi-Fi LAN portal: http://%s/\n", address.c_str());
        portalLog("Joined configured Wi-Fi network");
    } else if (joining && millis() - joinStartedAt >= 20000) {
        stopStation("Could not join configured Wi-Fi network");
    } else if (stationConnected && !connected) {
        stopStation("Lost connection to configured Wi-Fi network");
        startStationScan();
    }
}

String gnssDiagnostics(const PortalFix& fix)
{
    if (!fix.valid) return "<p>No real GPS fix recorded since boot.</p>";
    const PortalGnssDetails& info = fix.details;
    String text = "<pre>Fix: ";
    text += info.mode == 3 ? "3D" : "2D";
    if (fix.time[0]) {
        text += "\nFix time: ";
        text += fix.time;
        text += " UTC";
    }
    const char* labels[] = {"GPS", "BeiDou", "GLONASS", "Galileo"};
    const int counts[] = {info.gpsSatellites, info.beidouSatellites, info.glonassSatellites, info.galileoSatellites};
    for (size_t i = 0; i < 4; ++i) {
        text += "\nSatellites (";
        text += labels[i];
        text += "): ";
        text += String(counts[i]);
    }
    const char* dopLabels[] = {"HDOP", "PDOP", "VDOP"};
    const float dop[] = {info.hdop, info.pdop, info.vdop};
    for (size_t i = 0; i < 3; ++i) {
        text += '\n';
        text += dopLabels[i];
        text += ": ";
        text += dop[i] > 0 && isfinite(dop[i]) ? String(dop[i], 2) : "unavailable";
    }
    text += "\nAltitude (m): ";
    text += isfinite(info.altitude) && info.altitude != -9999 ? String(info.altitude, 1) : "unavailable";
    text += "\nSpeed (kn): ";
    text += isfinite(info.speedKnots) && info.speedKnots >= 0 ? String(info.speedKnots, 1) : "unavailable";
    text += "</pre>";
    return text;
}

String wifiDiagnostics()
{
    String text = "<pre>Station: ";
    text += stationConnected ? "connected" : scanning ? "scanning" : joining ? "connecting" : "disconnected";
    if (stationConnected) {
        text += "\nSSID: ";
        text += escapeHtml(WiFi.SSID().c_str());
        text += "\nIP address: ";
        text += WiFi.localIP().toString();
        text += "\nSignal: ";
        text += String(WiFi.RSSI());
        text += " dBm\nChannel: ";
        text += String(WiFi.channel());
        text += "\nBSSID: ";
        text += WiFi.BSSIDstr();
        text += "\nConnected for: ";
        text += String((millis() - stationConnectedAt) / 1000);
        text += " s";
    }
    text += "\nTracker hotspot: ";
    text += active.load() ? "active" : "off";
    if (active.load()) {
        text += "\nHotspot IP: ";
        text += WiFi.softAPIP().toString();
        text += "\nHotspot clients: ";
        text += String(WiFi.softAPgetStationNum());
    }
    text += "</pre>";
    return text;
}

void appendIntervalField(String& page, const char* label, const char* name, uint16_t seconds)
{
    page += "<label>";
    page += label;
    page += " (seconds)<input required type=number min=5 max=3600 name='";
    page += name;
    page += "' value='";
    page += String(seconds);
    page += "'></label>";
}

void sendPage()
{
    if (!authorizePortal()) return;
    lastActivity = millis();
    const String view = server.arg("view");
    String page = R"HTML(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Traccar Client</title>
<link rel=icon type=image/png href=/favicon.png>
<style>
*{box-sizing:border-box}body{margin:0;background:#121820;color:#edf2f7;font:16px system-ui}
main{max-width:38rem;margin:auto;padding:1.5rem}nav{display:flex;flex-wrap:wrap;gap:.5rem}nav a{padding:.4rem .65rem;border-radius:.35rem;text-decoration:none}nav a[aria-current]{background:#a5e5fc;color:#11202a}
section{margin:1.25rem 0;padding:1.25rem;background:#1d2733;border-radius:.75rem}
h1,h2{margin-top:0}label{display:block;margin:1rem 0}input,select,button{font:inherit}
input,select{display:block;width:100%;margin-top:.35rem;padding:.65rem;color:inherit;background:#121820;border:1px solid #8393a7;border-radius:.35rem}
button{background:#a5e5fc;color:#11202a;padding:.65rem 1rem;border:0;border-radius:.35rem}
a{color:#a5e5fc}pre{white-space:pre-wrap;overflow-wrap:anywhere;font-size:.85rem}
</style><main><h1>Traccar Client</h1><nav aria-label="Portal">
)HTML";
    const char* tabs[][2] = {{"", "Status"}, {"tracking", "Tracking"}, {"wifi", "Wi-Fi"},
                            {"opencellid", "OpenCelliD"}, {"diagnostics", "Diagnostics"}, {"logs", "Logs"}};
    for (const auto& tab : tabs) {
        page += "<a href='/?view=";
        page += tab[0];
        page += "'";
        if (view == tab[0]) page += " aria-current='page'";
        page += ">";
        page += tab[1];
        page += "</a>";
    }
    page += "</nav>";
    if (view == "tracking") {
        page += "<section><h2>Tracking</h2><form method=post action='/save'>";
        page += "<input type=hidden name=token value='";
        page += formToken;
        page += "'><label>Traccar URL<input required name=url maxlength=191 value='";
        page += escapeHtml(trackerSettings.url);
        page += "'></label><label>Device ID<input required name=id maxlength=63 value='";
        page += escapeHtml(trackerSettings.deviceId);
        page += "'></label><label>APN<input required name=apn maxlength=63 value='";
        page += escapeHtml(trackerSettings.apn);
        page += "'></label><label>Active profile<select name=profile><option value=battery";
        if (!trackerSettings.usbProfile) page += " selected";
        page += ">Battery</option><option value=usb";
        if (trackerSettings.usbProfile) page += " selected";
        page += ">USB</option></select></label><fieldset><legend>Battery</legend>";
        appendIntervalField(page, "Moving", "interval", trackerSettings.intervalSeconds);
        appendIntervalField(page, "No-fix heartbeat", "heartbeat", trackerSettings.heartbeatSeconds);
        appendIntervalField(page, "Stationary", "stationary", trackerSettings.stationarySeconds);
        page += "</fieldset><fieldset><legend>USB</legend>";
        appendIntervalField(page, "Moving", "usbInterval", trackerSettings.usbIntervalSeconds);
        appendIntervalField(page, "No-fix heartbeat", "usbHeartbeat", trackerSettings.usbHeartbeatSeconds);
        appendIntervalField(page, "Stationary", "usbStationary", trackerSettings.usbStationarySeconds);
        page += "</fieldset><p><button>Save and restart</button></p></form></section>";
    } else if (view == "wifi") {
        page += "<section><h2>Wi-Fi network</h2><p>LAN portal: ";
        page += stationConnected ? WiFi.localIP().toString() : "not connected";
        page += "</p>";
        if (onHotspot()) {
            page += "<form method=post action='/scan'><input type=hidden name=token value='";
            page += formToken;
            page += "'><button>Scan nearby networks</button></form><p>";
            page += scanMessage;
            page += " <a href='/?view=wifi'>Refresh</a></p>";
            if (nearbyCount) {
                page += "<label>Nearby networks<select onchange=\"if(this.value) document.getElementById('wifiSsid').value=this.value\">"
                        "<option value=''>Choose a network</option>";
                for (size_t i = 0; i < nearbyCount; ++i) {
                    const String ssid = escapeHtml(nearbyNetworks[i].ssid.c_str());
                    page += "<option value='";
                    page += ssid;
                    page += "'>";
                    page += ssid;
                    page += " (";
                    page += String(nearbyNetworks[i].rssi);
                    page += " dBm)</option>";
                }
                page += "</select></label>";
            }
            page += "<form method=post action='/wifi'><input type=hidden name=token value='";
            page += formToken;
            page += "'><label>Network name (SSID)<input name=wifiSsid id=wifiSsid maxlength=32 value='";
            page += escapeHtml(wifiSettings.ssid);
            page += "'></label><label>Wi-Fi password<input type=password name=wifiPassword maxlength=63></label>"
                    "<label>LAN portal password<input type=password name=lanPassword maxlength=63></label>"
                    "<p>Enter both passwords when saving a protected network. "
                    "Use at least 12 characters for the LAN portal password. Leave the SSID empty to remove the saved network.</p>"
                    "<button>Save Wi-Fi and restart</button></form>";
        } else {
            page += "<p>Connect to the tracker hotspot to edit Wi-Fi credentials.</p>";
        }
        page += "</section>";
    } else if (view == "diagnostics") {
        xSemaphoreTake(logMutex, portMAX_DELAY);
        const PortalFix fix = latestFix;
        const String radio(radioDiagnostics);
        const String gnss(gnssSearchDetails);
        const uint32_t updated = radioDiagnosticsUpdated;
        const bool pending = radioDiagnosticsBusy;
        xSemaphoreGive(logMutex);

        page += "<section><h2>GNSS quality</h2>";
        page += "<pre>";
        page += escapeHtml(gnss.c_str());
        page += "</pre>";
        page += gnssDiagnostics(fix);
        page += "</section><section><h2>SIM and mobile radio</h2>"
                "<form method=post action='/diagnostics'><input type=hidden name=token value='";
        page += formToken;
        page += "'><button>Read modem diagnostics</button></form><p>";
        if (pending) {
            page += "Reading the modem. ";
        } else if (updated) {
            page += "Read ";
            page += String((millis() - updated) / 1000);
            page += " seconds ago. ";
        }
        page += "<a href='/?view=diagnostics'>Refresh</a></p><pre>";
        page += escapeHtml(radio.c_str());
        page += "</pre></section><section><h2>Wi-Fi statistics</h2>";
        page += wifiDiagnostics();
        page += "</section>";
    } else if (view == "logs") {
        page += "<section><h2>Logs</h2>";
        page += "<p>Recent events since boot. Reload to update.</p>";
        page += "<a href='/logs'>Download logs</a><pre>";
        page += escapeHtml(recentEvents().c_str());
        page += "</pre></section>";
    } else if (view == "opencellid") {
        page += "<section><h2>OpenCelliD observation</h2><p>Capture the serving LTE cell with a GPS fix or enter your measured coordinates manually. "
                "Review the observation before sharing it.</p><form method=post action='/capture'>"
                "<input type=hidden name=token value='";
        page += formToken;
        page += "'><button name=mode value=gps>Capture GPS and LTE cell</button> "
                "<button name=mode value=manual>Capture cell for manual coordinates</button></form><p>";
        xSemaphoreTake(logMutex, portMAX_DELAY);
        const String captureMessage(observationMessage);
        const CellObservation snapshot = cellObservation;
        const bool ready = obsReady;
        xSemaphoreGive(logMutex);
        page += escapeHtml(captureMessage.c_str());
        page += " <a href='/?view=opencellid'>Refresh</a></p>";
        if (ready) {
            page += observationForm(snapshot);
            page += "<p><a href='/observation'>Download submission form</a> if this phone cannot "
                    "reach the internet while connected to the tracker.</p>";
        }
        page += "</section>";
    } else {
        page += "<section><h2>Tracker status</h2>";
        page += currentStatus();
        page += "<p><a href='/'>Refresh</a></p></section>";
    }
    page += "</main></html>";
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/html; charset=utf-8", page);
}

void saveSettings()
{
    if (!authorizePortal()) return;
    if (server.arg("token") != formToken) {
        server.send(403, "text/plain", "Reload the configuration page and try again.");
        return;
    }
    lastActivity = millis();
    TrackerSettings candidate{};
    const String profile = server.arg("profile");
    if ((profile != "battery" && profile != "usb") ||
        !readInterval("interval", candidate.intervalSeconds) ||
        !readInterval("heartbeat", candidate.heartbeatSeconds) ||
        !readInterval("stationary", candidate.stationarySeconds) ||
        !readInterval("usbInterval", candidate.usbIntervalSeconds) ||
        !readInterval("usbHeartbeat", candidate.usbHeartbeatSeconds) ||
        !readInterval("usbStationary", candidate.usbStationarySeconds) ||
        !readField("url", candidate.url, sizeof(candidate.url)) ||
        !readField("id", candidate.deviceId, sizeof(candidate.deviceId)) ||
        !readField("apn", candidate.apn, sizeof(candidate.apn))) {
        server.send(400, "text/plain", "Check all configuration fields and try again.");
        return;
    }
    candidate.usbProfile = profile == "usb";
    if (!validSettings(candidate)) {
        server.send(400, "text/plain",
                    "Check the URL, device ID and APN. Intervals must be 5 to 3600 seconds. In each profile, the stationary interval must be at least the moving interval.");
        return;
    }
    Preferences preferences;
    if (!preferences.begin("tracker", false) ||
        preferences.putBytes("settings-v3", &candidate, sizeof(candidate)) != sizeof(candidate)) {
        server.send(500, "text/plain", "Could not save to flash. Please try again.");
        return;
    }
    preferences.end();
    server.send(200, "text/plain", "Settings saved. The tracker is restarting and Wi-Fi will disconnect.");
    restartRequested = true;
}

void startAccessPoint()
{
    char ssid[24];
    snprintf(ssid, sizeof(ssid), "Traccar-%06lx",
             static_cast<unsigned long>(ESP.getEfuseMac() & 0xffffff));
#ifdef PORTAL_WIFI_PASSWORD
    constexpr char password[] = PORTAL_WIFI_PASSWORD;
#else
    constexpr char password[] = "traccar1";
#endif
    static_assert(sizeof(password) >= 9 && sizeof(password) <= 64,
                  "PORTAL_WIFI_PASSWORD must have 8 to 63 characters");
    active.store(true);
    if (!WiFi.softAP(ssid, password)) {
        WiFi.softAPdisconnect(true);
        active.store(false);
        portalLog("Local Wi-Fi could not start");
        return;
    }
    lastActivity = millis();
    Serial.printf("Local portal: %s at http://%s/\n", ssid, WiFi.softAPIP().toString().c_str());
    portalLog("Local configuration portal opened");
}

void portalTask(void*)
{
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    startStationScan();
    server.on("/", HTTP_GET, sendPage);
    server.on("/favicon.png", HTTP_GET, [] {
        server.sendHeader("Cache-Control", "public, max-age=3600");
        server.send_P(200, "image/png", reinterpret_cast<const char*>(portalIcon), sizeof(portalIcon));
    });
    server.on("/wifi", HTTP_POST, saveWifi);
    server.on("/scan", HTTP_POST, [] {
        if (!onHotspot() || server.arg("token") != formToken) {
            server.send(403, "text/plain", "Connect to the tracker hotspot to scan for networks.");
            return;
        }
        lastActivity = millis();
        startStationScan(true);
        server.sendHeader("Location", "/?view=wifi");
        server.send(303);
    });
    server.on("/save", HTTP_POST, saveSettings);
    server.on("/capture", HTTP_POST, [] {
        if (!authorizePortal()) return;
        if (server.arg("token") != formToken) {
            server.send(403, "text/plain", "Reload the configuration page and try again.");
            return;
        }
        lastActivity = millis();
        xSemaphoreTake(logMutex, portMAX_DELAY);
        if (!obsBusy) {
            obsReady = false;
            obsBusy = true;
            const bool manual = server.arg("mode") == "manual";
            obsRequested.store(manual ? ObservationMode::Manual : ObservationMode::Gps);
            observationMessage = manual ? "Reading the serving LTE cell. Refresh to see the result." :
                                 "Waiting for the next GPS reading. Refresh to see the result.";
        }
        xSemaphoreGive(logMutex);
        server.sendHeader("Location", "/?view=opencellid");
        server.send(303);
    });
    server.on("/observation", HTTP_GET, [] {
        if (!authorizePortal()) return;
        lastActivity = millis();
        xSemaphoreTake(logMutex, portMAX_DELAY);
        const CellObservation snapshot = cellObservation;
        const bool ready = obsReady;
        xSemaphoreGive(logMutex);
        if (!ready) {
            server.send(404, "text/plain", "No observation available.");
            return;
        }
        server.sendHeader("Cache-Control", "no-store");
        server.sendHeader("Content-Disposition", "attachment; filename=opencellid-observation.html");
        server.send(200, "text/html; charset=utf-8",
                    "<!doctype html><meta charset=utf-8><title>OpenCelliD observation</title>"
                    "<h1>Submit observation to OpenCelliD</h1>" + observationForm(snapshot));
    });
    server.on("/diagnostics", HTTP_POST, [] {
        if (!authorizePortal()) return;
        if (server.arg("token") != formToken) {
            server.send(403, "text/plain", "Reload the diagnostics page and try again.");
            return;
        }
        lastActivity = millis();
        xSemaphoreTake(logMutex, portMAX_DELAY);
        if (!radioDiagnosticsBusy) {
            radioDiagnosticsBusy = true;
            radioDiagnosticsRequested.store(true);
        }
        xSemaphoreGive(logMutex);
        server.sendHeader("Location", "/?view=diagnostics");
        server.send(303);
    });
    server.on("/logs", HTTP_GET, [] {
        if (!authorizePortal()) return;
        lastActivity = millis();
        server.sendHeader("Cache-Control", "no-store");
        server.sendHeader("Content-Disposition", "attachment; filename=traccar.log");
        server.send(200, "text/plain; charset=utf-8", recentEvents());
    });

    bool pressed = false;
    bool handled = false;
    uint32_t pressedAt = 0;
    bool serverRunning = false;
    for (;;) {
        const bool buttonDown = digitalRead(buttonPin) == LOW;
        if (buttonDown && !pressed) pressedAt = millis();
        if (!buttonDown) handled = false;
        if (buttonDown && !handled && millis() - pressedAt >= 1000) {
            handled = true;
            if (!active.load()) startAccessPoint();
            lastActivity = millis();
            startStationScan(active.load());
        }
        pressed = buttonDown;

        if (stationInUse.load()) serviceStation();
        const bool reachable = active.load() || stationConnected;
        if (reachable && !serverRunning) {
            snprintf(formToken, sizeof(formToken), "%08lx%08lx",
                     static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
            server.begin();
        }
        if (!reachable && serverRunning) server.stop();
        serverRunning = reachable;
        if (serverRunning) {
            server.handleClient();
            if (restartRequested) {
                vTaskDelay(pdMS_TO_TICKS(750));
                ESP.restart();
            }
            if (active.load() && millis() - lastActivity >= idleTimeout) {
                WiFi.softAPdisconnect(true);
                active.store(false);
                xSemaphoreTake(logMutex, portMAX_DELAY);
                obsRequested.store(ObservationMode::None);
                obsReady = obsBusy = false;
                observationMessage = "No observation captured.";
                xSemaphoreGive(logMutex);
                portalLog("Local configuration portal timed out");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}
}  // namespace

void portalSetFix(double latitude, double longitude, const char* measuredAt, const PortalGnssDetails& details)
{
    if (!logMutex || !isfinite(latitude) || !isfinite(longitude) ||
        fabs(latitude) > 90 || fabs(longitude) > 180) return;
    xSemaphoreTake(logMutex, portMAX_DELAY);
    latestFix.valid = true;
    latestFix.latitude = latitude;
    latestFix.longitude = longitude;
    latestFix.details = details;
    snprintf(latestFix.time, sizeof(latestFix.time), "%s", measuredAt);
    xSemaphoreGive(logMutex);
}

bool takeDiagnosticsRequest()
{
    return radioDiagnosticsRequested.exchange(false);
}

void finishDiagnostics(const char* radioText, const char* gnssText)
{
    xSemaphoreTake(logMutex, portMAX_DELAY);
    snprintf(radioDiagnostics, sizeof(radioDiagnostics), "%s", radioText);
    snprintf(gnssSearchDetails, sizeof(gnssSearchDetails), "%s", gnssText);
    radioDiagnosticsUpdated = millis();
    radioDiagnosticsBusy = false;
    xSemaphoreGive(logMutex);
}

bool portalRequestPending()
{
    return obsRequested.load() != ObservationMode::None || radioDiagnosticsRequested.load();
}

ObservationMode takeObservationRequest()
{
    return obsRequested.exchange(ObservationMode::None);
}

void finishObservation(const CellObservation* observation, const char* message)
{
    xSemaphoreTake(logMutex, portMAX_DELAY);
    if (obsBusy) {
        obsReady = observation != nullptr;
        if (observation) cellObservation = *observation;
        observationMessage = message;
        obsBusy = false;
    }
    xSemaphoreGive(logMutex);
}

void portalSetVoltages(uint16_t batteryMv, uint16_t modemSupplyMv)
{
    if (!logMutex) return;
    xSemaphoreTake(logMutex, portMAX_DELAY);
    batteryMillivolts = batteryMv;
    modemSupplyMillivolts = modemSupplyMv;
    xSemaphoreGive(logMutex);
}

void setupPortal()
{
    Preferences preferences;
    TrackerSettings saved = trackerSettings;
    bool loaded = false;
    if (preferences.begin("tracker", true)) {
        WifiSettings savedWifi{};
        if (preferences.getBytesLength("wifi-v1") == sizeof(savedWifi) &&
            preferences.getBytes("wifi-v1", &savedWifi, sizeof(savedWifi)) == sizeof(savedWifi) &&
            memchr(savedWifi.ssid, 0, sizeof(savedWifi.ssid)) &&
            memchr(savedWifi.password, 0, sizeof(savedWifi.password)) &&
            memchr(savedWifi.portalPassword, 0, sizeof(savedWifi.portalPassword)) &&
            strlen(savedWifi.portalPassword) >= 12) {
            wifiSettings = savedWifi;
        }
        if (preferences.getBytesLength("settings-v3") == sizeof(saved)) {
            loaded = preferences.getBytes("settings-v3", &saved, sizeof(saved)) == sizeof(saved);
        } else if (preferences.getBytesLength("settings-v2") == intervalSettingsSize) {
            loaded = preferences.getBytes("settings-v2", &saved, intervalSettingsSize) == intervalSettingsSize;
        } else if (preferences.getBytesLength("settings-v1") == originalSettingsSize) {
            loaded = preferences.getBytes("settings-v1", &saved, originalSettingsSize) == originalSettingsSize;
            saved.stationarySeconds = max(saved.stationarySeconds, saved.intervalSeconds);
        }
    }
    if (loaded &&
        memchr(saved.url, '\0', sizeof(saved.url)) &&
        memchr(saved.deviceId, '\0', sizeof(saved.deviceId)) &&
        memchr(saved.apn, '\0', sizeof(saved.apn)) &&
        validSettings(saved)) {
        trackerSettings = saved;
    }

    pinMode(buttonPin, INPUT_PULLUP);
    gpio_wakeup_enable(buttonPin, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    logMutex = xSemaphoreCreateMutex();
    if (logMutex && xTaskCreate(portalTask, "portal", 10240, nullptr, 1, nullptr) == pdPASS) {
        portalLog("Tracker started");
    } else {
        Serial.println("Could not start local portal task");
    }
}

bool portalNeedsAwake()
{
    return active.load() || stationInUse.load() || digitalRead(buttonPin) == LOW;
}

void portalLog(const char* message, PortalStatus status)
{
    if (!logMutex) return;
    xSemaphoreTake(logMutex, portMAX_DELAY);
    Event& event = events[nextEvent];
    event.seconds = millis() / 1000;
    event.timestamp = time(nullptr);
    snprintf(event.message, sizeof(event.message), "%s", message);
    switch (status) {
        case PortalStatus::Mobile: mobileStatus = event; break;
        case PortalStatus::Gnss: gnssStatus = event; break;
        case PortalStatus::UploadSuccess: lastUpload = event; break;
        case PortalStatus::Event: break;
    }
    nextEvent = (nextEvent + 1) % logCapacity;
    if (eventCount < logCapacity) ++eventCount;
    xSemaphoreGive(logMutex);
}
#endif
