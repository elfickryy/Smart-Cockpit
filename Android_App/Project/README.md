# Smart Cockpit Sender (Android)

Native Android app for sending phone status and navigation/notification data to the ESP32-C3 Smart Cockpit over BLE.

## Firmware protocol

- BLE service: `9f4c0001-6b7d-4a2e-9c10-1234567890ab`
- Status characteristic: `9f4c0002-6b7d-4a2e-9c10-1234567890ab`
- Navigation characteristic: `9f4c0003-6b7d-4a2e-9c10-1234567890ab`
- Wallpaper transfer characteristic: `9f4c0004-6b7d-4a2e-9c10-1234567890ab`
- Status examples: `BAT=85;TIME=09:41:20;TEMP=34.5` and `WA=Andi|Sudah sampai?`
- GPS telemetry uses the navigation characteristic. Google Maps app route data is not exposed through this protocol.

The app sends phone battery, phone-battery temperature, and time automatically while connected. Temperature comes from Android's battery-temperature reading, not an ambient or vehicle sensor. WhatsApp forwarding requires notification access. The in-app navigation screen uses MapLibre with OpenStreetMap data from OpenFreeMap and obtains road routes and turn steps from OSRM. It does not read the active route from the separate Google Maps app.

Wallpaper JPG files are selected in the app and uploaded over BLE (maximum 128 KB). The firmware writes to a temporary LittleFS file, validates JPEG markers, and replaces `/wall.jpg` only after a complete successful transfer. Wi-Fi/AP wallpaper upload has been removed. BLE wallpaper upload requires flashing the updated ESP32 firmware that advertises characteristic `...0004`.


## Build

From PowerShell in this folder:

    .\gradlew.bat assembleDebug

The APK is written to `app/build/outputs/apk/debug/app-debug.apk`. To install over USB after enabling Developer Options and USB debugging:

    adb install -r app/build/outputs/apk/debug/app-debug.apk

Or open this `android-app` folder in Android Studio and run the `app` configuration. The project targets Android 8.0+ (API 26+) and uses SDK 36.

## First use

1. Keep the ESP32 upright, power it on, then tap **Cari & sambungkan**. Grant Nearby devices/Bluetooth permissions.
2. Tap **Aktifkan akses notifikasi** and enable Smart Cockpit in Android settings to forward WhatsApp notifications.
3. Phone battery, phone-battery temperature (when Android reports it), and time are sent automatically over BLE.
4. Tap **Pilih JPG & upload** to send a wallpaper over BLE; wait for the app to report that it was saved.
5. Start GPS telemetry with **Mulai navigasi live**. This reports phone GPS position, speed, and GPS course; it does not provide Google Maps route guidance.

For turn-by-turn navigation, tap **Buka peta & pilih tujuan**, then tap a destination on the map and choose **Hitung rute dari GPS**. Keep the app open and connected to the ESP32. The phone map shows the OSM basemap and calculated route. The app also sends a small MapLibre-rendered map frame to the ESP32 about every 12 seconds; it is generated from map tiles and route data, not captured from the phone screen. Separate BLE messages carry actual GPS fix, speed/course, next route step, road name, and distance to the maneuver. Map frames use a separate temporary file and do not replace the user's wallpaper. The free public OSRM routing endpoint and OpenFreeMap tiles require internet and are community services without a service-level guarantee. OSRM requests are made only when calculating a route, not on every GPS update. Map and route quality depend on OpenStreetMap coverage. Standard OSM data attribution appears in both map views.

The plain **Mulai navigasi live** control is GPS telemetry only; it does not calculate a route.
