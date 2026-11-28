#include "utilities.h"

#if defined(LILYGO_T_A7670)
#include "portal.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <atomic>
#include <ctime>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>

TrackerSettings trackerSettings = {TRACCAR_URL, TRACCAR_DEVICE_ID, NETWORK_APN, 20};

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
char formToken[17];
uint32_t lastActivity;
bool restartRequested = false;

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
           settings.intervalSeconds >= 5 && settings.intervalSeconds <= 3600;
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
    xSemaphoreGive(logMutex);

    String status = "<p>Mobile: ";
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
    return status;
}

void sendPage()
{
    lastActivity = millis();
    String page = R"HTML(<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Traccar Client</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#121820;color:#edf2f7;font:16px system-ui}
main{max-width:38rem;margin:auto;padding:1.5rem}nav{display:flex;gap:1rem}
section{margin:1.25rem 0;padding:1.25rem;background:#1d2733;border-radius:.75rem}
h1,h2{margin-top:0}label{display:block;margin:1rem 0}input,button{font:inherit}
input{display:block;width:100%;margin-top:.35rem;padding:.65rem;color:inherit;background:#121820;border:1px solid #8393a7;border-radius:.35rem}
button{background:#a5e5fc;color:#11202a;padding:.65rem 1rem;border:0;border-radius:.35rem}
a{color:#a5e5fc}pre{white-space:pre-wrap;overflow-wrap:anywhere;font-size:.85rem}
</style><main><h1>Traccar Client</h1><nav><a href="#configuration">Configuration</a>
<a href="#status">Status &amp; logs</a></nav><section id="configuration"><h2>Configuration</h2>
<form method="post" action="/save">)HTML";
    page += "<input type=hidden name=token value='";
    page += formToken;
    page += "'><label>Traccar URL<input required name=url maxlength=191 value='";
    page += escapeHtml(trackerSettings.url);
    page += "'></label><label>Device ID<input required name=id maxlength=63 value='";
    page += escapeHtml(trackerSettings.deviceId);
    page += "'></label><label>APN<input required name=apn maxlength=63 value='";
    page += escapeHtml(trackerSettings.apn);
    page += "'></label><label>Upload interval (seconds)<input required name=interval type=number min=5 max=3600 value='";
    page += String(trackerSettings.intervalSeconds);
    page += "'></label><button>Save and restart</button></form></section>";
    page += "<section id=status><h2>Status &amp; logs</h2>";
    page += currentStatus();
    page += "<p>Recent events since boot. Reload to update.</p>";
    page += "<a href='/logs'>Download logs</a><pre>";
    page += escapeHtml(recentEvents().c_str());
    page += "</pre></section></main></html>";
    server.sendHeader("Cache-Control", "no-store");
    server.send(200, "text/html; charset=utf-8", page);
}

void saveSettings()
{
    if (server.arg("token") != formToken) {
        server.send(403, "text/plain", "Reload the configuration page and try again.");
        return;
    }
    lastActivity = millis();
    TrackerSettings candidate{};
    const String interval = server.arg("interval");
    if (interval.isEmpty() || interval.length() > 4 ||
        interval.length() != strspn(interval.c_str(), "0123456789") ||
        !readField("url", candidate.url, sizeof(candidate.url)) ||
        !readField("id", candidate.deviceId, sizeof(candidate.deviceId)) ||
        !readField("apn", candidate.apn, sizeof(candidate.apn))) {
        server.send(400, "text/plain", "Check all configuration fields and try again.");
        return;
    }
    candidate.intervalSeconds = interval.toInt();
    if (!validSettings(candidate)) {
        server.send(400, "text/plain",
                    "Enter an HTTP(S) URL, a valid device ID and APN, and an interval of 5 to 3600 seconds.");
        return;
    }
    Preferences preferences;
    if (!preferences.begin("tracker", false) ||
        preferences.putBytes("settings-v1", &candidate, sizeof(candidate)) != sizeof(candidate)) {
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
    WiFi.mode(WIFI_AP);
    snprintf(formToken, sizeof(formToken), "%08lx%08lx",
             static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
    if (!WiFi.softAP(ssid, password)) {
        WiFi.mode(WIFI_OFF);
        active.store(false);
        portalLog("Local Wi-Fi could not start");
        return;
    }
    server.begin();
    lastActivity = millis();
    Serial.printf("Local portal: %s at http://%s/\n", ssid, WiFi.softAPIP().toString().c_str());
    portalLog("Local configuration portal opened");
}

void portalTask(void*)
{
    server.on("/", HTTP_GET, sendPage);
    server.on("/save", HTTP_POST, saveSettings);
    server.on("/logs", HTTP_GET, [] {
        lastActivity = millis();
        server.sendHeader("Cache-Control", "no-store");
        server.sendHeader("Content-Disposition", "attachment; filename=traccar.log");
        server.send(200, "text/plain; charset=utf-8", recentEvents());
    });

    bool pressed = false;
    bool handled = false;
    uint32_t pressedAt = 0;
    for (;;) {
        const bool buttonDown = digitalRead(buttonPin) == LOW;
        if (buttonDown && !pressed) pressedAt = millis();
        if (!buttonDown) handled = false;
        if (buttonDown && !handled && millis() - pressedAt >= 1000) {
            handled = true;
            if (!active.load()) startAccessPoint();
        }
        pressed = buttonDown;

        if (active.load()) {
            server.handleClient();
            if (restartRequested) {
                vTaskDelay(pdMS_TO_TICKS(750));
                ESP.restart();
            }
            if (millis() - lastActivity >= idleTimeout) {
                server.stop();
                WiFi.softAPdisconnect(true);
                WiFi.mode(WIFI_OFF);
                active.store(false);
                portalLog("Local configuration portal timed out");
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}
}  // namespace

void setupPortal()
{
    Preferences preferences;
    TrackerSettings saved{};
    if (preferences.begin("tracker", true) &&
        preferences.getBytesLength("settings-v1") == sizeof(saved) &&
        preferences.getBytes("settings-v1", &saved, sizeof(saved)) == sizeof(saved) &&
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
    return active.load() || digitalRead(buttonPin) == LOW;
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
