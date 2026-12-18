SMART COCKPIT - PAKET UPDATE
============================

Isi folder:
- ESP32_Firmware/SMART_COCKPIT_V3_CLEAN_UI/ : sketch + header + data LittleFS
- Android_App/APK/SmartCockpit.apk          : APK siap instal
- Android_App/Project/                      : source project Android lengkap

A. UPDATE ESP32
---------------
1. Install Arduino IDE dan board package "esp32 by Espressif Systems" versi 3.3.12 (atau versi yang kompatibel dengan library di proyek).
2. Install library LovyanGFX melalui Library Manager.
3. Buka:
   ESP32_Firmware/SMART_COCKPIT_V3_CLEAN_UI/SMART_COCKPIT_V3_CLEAN_UI.ino
4. Pilih board: ESP32C3 Dev Module.
5. Pilih Partition Scheme: Huge APP (FQBN option `PartitionScheme=huge_app`). Partisi ini harus menyediakan SPIFFS/LittleFS sekitar 1 MB.
6. Pilih port USB ESP32 yang benar, lalu Upload sketch.
7. Upload isi folder `data` ke LittleFS menggunakan tool/plugin LittleFS Data Upload yang sesuai untuk Arduino-ESP32 3.x. Jangan unggah folder `data` sebagai folder bertingkat; file `nailong.rgb565` harus berada di root filesystem sebagai `/nailong.rgb565`.
8. Buka Serial Monitor 115200 baud. Normalnya akan muncul `BLE ready`; jika terlihat `BLE INIT FAILED`, catat tahap dan nilai heap.

BLE wallpaper upload menggunakan UUID characteristic `9f4c0004-6b7d-4a2e-9c10-1234567890ab`, menyimpan JPEG maksimum 128 KB ke LittleFS secara atomik. Wi-Fi/AP upload tidak lagi dipakai.

B. UPDATE APLIKASI ANDROID
--------------------------
Opsi cepat: instal `Android_App/APK/SmartCockpit.apk`.

Opsi build dari source:
1. Buka folder `Android_App/Project` di Android Studio; atau jalankan `gradlew.bat assembleDebug` dari folder tersebut.
2. APK hasil build berada di `app/build/outputs/apk/debug/app-debug.apk`.

Saat pertama kali dipakai, izinkan Nearby devices/Bluetooth. Untuk meneruskan notifikasi, aktifkan Smart Cockpit di menu khusus Android "Notification access". Wallpaper dipilih lewat tombol "Pilih JPG & upload" setelah BLE tersambung.

Navigasi rute gratis: sambungkan BLE, pastikan HP online, lalu di aplikasi pilih "Buka peta & pilih tujuan". Ketuk tujuan pada peta OpenStreetMap, kemudian tekan "Hitung rute dari GPS". MapLibre menampilkan peta dan garis rute, lalu mengirim frame peta yang dirender ke layar bulat sekitar tiap 12 detik (bukan rekaman layar HP). Instruksi belokan, nama jalan, jarak rute, serta GPS aktual dikirim terpisah ke ESP32. Aplikasi tidak membaca rute aktif dari Google Maps. Routing memakai server demo OSRM gratis dan layanan peta OpenFreeMap; keduanya layanan komunitas tanpa jaminan uptime. Biaya API key tidak diperlukan, tetapi internet diperlukan.

Frame peta pada ESP32 diperbarui berkala selama navigasi berlangsung. Layanan rute gratis dapat berubah atau tidak tersedia sewaktu-waktu.
