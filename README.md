# Smart Cockpit

Dashboard project for an ESP32-C3 round display and an Android companion app. The Android source sends phone telemetry and navigation data over BLE; firmware renders the dashboard, alerts, and navigation cues.

## Project layout

- `ESP32_Firmware/SMART_COCKPIT_V3_CLEAN_UI/` — Arduino sketch, BLE wallpaper/map-frame receiver, and LittleFS assets.
- `Android_App/Project/` — Android Studio/Gradle source for the companion app.
- `README_INSTALL.txt` — Indonesian installation and setup instructions.

Generated Android build folders and the prebuilt APK are excluded from Git. Build the APK from source using the steps below.

## Android app

Requires Android Studio with Android SDK 36, or Java 17 and the included Gradle wrapper. From PowerShell:

```powershell
cd Android_App/Project
./gradlew.bat assembleDebug
```

The APK is created at `app/build/outputs/apk/debug/app-debug.apk`.

The app sends phone battery level, battery temperature when Android provides it, and time over BLE. Temperature is the phone battery sensor reading, not ambient or vehicle temperature. Navigation uses MapLibre/OpenStreetMap tiles and OSRM road routes; it does not read an active route from the separate Google Maps app. Internet is required for map tiles and route requests. Public map/routing endpoints are community services and have no uptime guarantee.

## ESP32 firmware

Open `ESP32_Firmware/SMART_COCKPIT_V3_CLEAN_UI/SMART_COCKPIT_V3_CLEAN_UI.ino` in Arduino IDE. Use an ESP32-C3 board definition (not Arduino Uno), install LovyanGFX, and follow `README_INSTALL.txt` for the partition scheme and LittleFS asset upload. The firmware expects ESP32 Arduino core 3.x BLE APIs.

## BLE overview

- Service: `9f4c0001-6b7d-4a2e-9c10-1234567890ab`
- Status: `9f4c0002-6b7d-4a2e-9c10-1234567890ab`
- Navigation: `9f4c0003-6b7d-4a2e-9c10-1234567890ab`
- Wallpaper and map frame transfer: `9f4c0004-6b7d-4a2e-9c10-1234567890ab`
