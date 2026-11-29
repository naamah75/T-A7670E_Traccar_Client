<p align="center">
  <img src="docs/logo.png" alt="T-A7670E Traccar Client" width="220">
</p>

<p align="center"><strong>Traccar client for LilyGO boards with PlatformIO</strong></p>

# T-A7670E Traccar Client

`PlatformIO` version based on the official LilyGO `examples/Traccar` example.

This repository started as a `T-A7670E` project, but it also includes `PlatformIO` environments for multiple LilyGO board variants supported by the same upstream example.

## Project Base

- reference source: `Xinyuan-LilyGO/LilyGo-Modem-Series/examples/Traccar`
- primary target board: `LilyGO T-A7670E`
- framework: Arduino with PlatformIO
- primary modem target: `A7670E`

## Supported Boards

- `LilyGO T-A7670E`
- `LilyGO T-Call A7670 V1.0`
- `LilyGO T-Call A7670 V1.1`
- `LilyGO T-SIM7670G-S3`
- `LilyGO T-A7608X`
- `LilyGO T-A7608X-S3`
- `LilyGO SIM7000G`
- `LilyGO SIM7070G`
- `LilyGO SIM7600X`
- `LilyGO SIM7000G-S3 Standard`
- `LilyGO SIM7080G-S3 Standard`
- `LilyGO SIM7670G-S3 Standard`
- `LilyGO A7670X-S3 Standard`
- `LilyGO SIM7600X-S3 Standard`
- `LilyGO T-SIM7080G-S3`
- `LilyGO T-Relay S3 SimShield`
- `LilyGO T-PCIE` variants
- `LilyGO T-ETH Elite` variants
- `LilyGO T-Internet-COM` variants

## Structure

- `src/main.cpp`: PlatformIO port of the official Traccar example
- `src/utilities.h`: LilyGO board pin and modem selection macros
- `config.h`: local untracked configuration
- `config.example.h`: public configuration template

## Local Configuration

`config.h` stays local and is not pushed.

Current template:

```cpp
#pragma once

#define TRACCAR_DEVICE_ID "your-device-id"
#define TRACCAR_URL "http://your-traccar-host:port/"

#define NETWORK_APN "your-apn"
#define GSM_PIN ""

#define USE_IPV6_ACCESS_POINT 0
#define DEBUG_SKETCH 1
// #define DUMP_AT_COMMANDS 1
```

## Local configuration portal (T-A7670E)

1. With the firmware already running, hold the **IO0** button near the ESP32 for one second. Holding it during reset or power-on enters download mode.
2. Join the **Traccar-…** Wi-Fi network using the default password `traccar1`. To set a device-specific passphrase, define `PORTAL_WIFI_PASSWORD` in your local `config.h` (8–63 characters).
3. Open **http://192.168.4.1/**. Under **Tracking**, you can change the Traccar URL, device ID, APN and the upload intervals for movement, stationary fixes and no-fix heartbeats. **Save and restart** stores the settings in flash. On subsequent starts, these four values override their compiled defaults. The SIM PIN and other firmware options still come from the local configuration.
4. **Status** shows network and GNSS status, the last real GPS fix with coordinates and UTC when available, and the last successful report. **Diagnostics** shows satellite counts by constellation and fix quality, and can query the GNSS receiver even without a fix, plus SIM status, operator, registration, signal and LTE cell details. It also shows Wi-Fi signal, channel, address and hotspot client count. **Logs** shows recent firmware events. Reload the page for current events or download them as text. The log holds up to 32 events in RAM and clears at restart.

To contribute to OpenCelliD, open **OpenCelliD observation**, capture a GPS fix and serving LTE cell, and refresh to review the measurement. If the tracker has no GPS fix, choose **Capture cell for manual coordinates** and enter the coordinates measured at the tracker location during that observation. Enter your Access Token and submit from the form. The browser sends the token and observation directly to OpenCelliD over HTTPS. If the phone has no internet while on tracker Wi-Fi, download the submission form, reconnect to the internet and open the downloaded HTML file. The tracker clears the observation when the portal closes.

Under **Tracking**, select the **Battery** or **USB** reporting profile manually. Existing reporting intervals are retained in the Battery profile. The USB defaults are 10 seconds moving and 60 seconds stationary or without a fix. Each profile has its own configurable intervals. The T-A7670E does not expose a documented USB power detection input, so switching profiles is manual and applies after **Save and restart**.

The access point shuts down after five minutes without a page or log request. It works without mobile coverage.

To join your own 2.4 GHz Wi-Fi, open the portal from the tracker hotspot and open **Wi-Fi** and select an SSID from the nearby networks or enter it manually. Use **Scan nearby networks** to refresh the list. Enter the network password and a distinct LAN portal password. The tracker looks for the saved SSID at boot and when IO0 is held again. If it joins, the serial monitor and hotspot portal show the LAN IP address. On the LAN, browse to that IP and sign in with username `traccar` and the LAN portal password. The portal uses local HTTP, so use a trusted network. The cellular modem still sends reports to Traccar. The ESP32 stays awake while the LAN portal is available.

## Build

```bash
pio run
```

To select a board environment other than the default one:

```bash
pio run -e t-a7670e
pio run -e t-call-a7670-v1-0
pio run -e sim7000g
```

The `PlatformIO` environments cover the main board-specific defines from the original LilyGO example.

## Upload

```bash
pio run -t upload
```

## Serial Monitor

```bash
pio device monitor -b 115200
```

## Tracker recovery and diagnostics

The tracker retries modem startup, network registration, mobile data activation and GNSS setup with a delay that grows from 5 to 60 seconds. After three consecutive upload failures it rechecks registration and reopens the mobile data context. The tracker resumes reporting when service returns. While mobile data is active and GNSS has no fix, the tracker sends a heartbeat immediately if it has not tried to report yet, then at the configured no-fix interval (120 seconds by default). The heartbeat sends `heartbeat=true` and `valid=false` without coordinates. Traccar can associate it with the last known position. On T-A7670E, fixes within 30 m of the last accepted position use the stationary interval (300 seconds by default). The tracker checks for movement at the normal upload interval (20 seconds by default). Previously saved portal settings migrate automatically. The tracker sets its clock from a GNSS fix or from modem time when available. Heartbeats include UTC when the clock has been set. Otherwise Traccar supplies the receipt time. Local logs show UTC for events recorded after synchronization and elapsed time since boot for earlier events.

On A7670/A7608 modems the heartbeat includes the serving LTE cell when available. For an approximate position, enable LBS geolocation on the Traccar server and configure a provider. Allow invalid positions to be processed and leave the Wi-Fi requirement disabled for cell-only reports. If the modem cannot provide cell data, the tracker still sends the heartbeat.

Raw GNSS logging requires `DEBUG_GPS_RAW=1` in `config.h`. T-A7670E reports battery rail voltage from the onboard ADC and modem supply voltage from AT+CBC in both GPS reports and heartbeats when the readings are valid. The modem supply voltage is the module input rail, not the USB 5 V input. Battery percentage is omitted because a measured voltage alone does not establish state of charge.

## Notes

- the current base is the official LilyGO example, not `sim7000-tracker`
- Traccar transport uses plain `HTTP` by default against the configured server
- GNSS handling uses the LilyGO `TinyGSM` fork required by the upstream example
