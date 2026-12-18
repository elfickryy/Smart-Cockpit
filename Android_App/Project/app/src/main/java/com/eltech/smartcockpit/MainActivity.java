package com.eltech.smartcockpit;

import android.Manifest;
import android.app.AlertDialog;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothManager;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.Uri;
import android.content.pm.PackageManager;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import android.bluetooth.BluetoothGatt;
import android.os.ParcelUuid;
import android.content.pm.ServiceInfo;
import android.content.res.ColorStateList;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public class MainActivity extends Activity {
    private static final int REQUEST_BLE_PERMISSIONS = 100;
    private static final int REQUEST_ENABLE_BLUETOOTH = 101;
    private static final int REQUEST_WALLPAPER_FILE = 102;
    private static final int REQUEST_LOCATION_PERMISSIONS = 103;
    private static final int COLOR_BG = 0xFF0A1020;
    private static final int COLOR_CARD = 0xFF141E32;
    private static final int COLOR_CYAN = 0xFF36D6E7;
    private static final int COLOR_WHITE = 0xFFF3F7FF;
    private static final int COLOR_MUTED = 0xFF9AAAC4;
    private static final int COLOR_RED = 0xFFFF6B6B;
    private static final int COLOR_GREEN = 0xFF55D6A0;

    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Runnable phoneDataRefresh = new Runnable() {
        @Override public void run() { refreshPhoneData(); handler.postDelayed(this, 30_000L); }
    };
    private BluetoothAdapter bluetoothAdapter;
    private BluetoothLeScanner scanner;
    private ScanCallback scanCallback;
    private TextView connectionText;
    private TextView batteryText;
    private TextView notificationAccessText;
    private TextView logText;
    private Button liveNavButton;
    private TextView liveNavText;
    private boolean liveNavActive;
    private boolean receiverRegistered;

    private final BroadcastReceiver serviceReceiver = new BroadcastReceiver() {
        @Override public void onReceive(Context context, Intent intent) {
            if (intent != null && CockpitBleService.ACTION_STATE.equals(intent.getAction())) {
                String state = intent.getStringExtra(CockpitBleService.EXTRA_STATE);
                if (state != null) {
                    setConnectionState(state);
                    if (liveNavText != null && (state.toLowerCase(Locale.ROOT).contains("gps") || state.toLowerCase(Locale.ROOT).contains("navigasi live"))) {
                        liveNavText.setText(state);
                    }
                }
            }
        }
    };

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        getWindow().setStatusBarColor(COLOR_BG);
        getWindow().setNavigationBarColor(COLOR_BG);
        BluetoothManager manager = (BluetoothManager) getSystemService(BLUETOOTH_SERVICE);
        bluetoothAdapter = manager == null ? null : manager.getAdapter();
        setContentView(buildUi());
        refreshPhoneData();
        refreshNotificationAccess();
    }

    @SuppressLint("UnspecifiedRegisterReceiverFlag")
    @Override protected void onStart() {
        super.onStart();
        IntentFilter filter = new IntentFilter(CockpitBleService.ACTION_STATE);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(serviceReceiver, filter, Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(serviceReceiver, filter);
        receiverRegistered = true;
    }

    @Override protected void onStop() {
        if (receiverRegistered) {
            unregisterReceiver(serviceReceiver);
            receiverRegistered = false;
        }
        stopScan();
        super.onStop();
    }

    @Override protected void onResume() {
        super.onResume();
        refreshNotificationAccess();
        refreshPhoneData();
        handler.removeCallbacks(phoneDataRefresh);
        handler.postDelayed(phoneDataRefresh, 30_000L);
    }

    @Override protected void onPause() {
        handler.removeCallbacks(phoneDataRefresh);
        super.onPause();
    }

    private View buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setBackgroundColor(COLOR_BG);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setPadding(dp(20), dp(20), dp(20), dp(28));
        scroll.addView(page);

        TextView eyebrow = text("EL TECH  •  BLUETOOTH LE", 12, COLOR_CYAN, true);
        page.addView(eyebrow);
        page.addView(text("Smart Cockpit", 30, COLOR_WHITE, true), margin(0, 3, 0, 3));
        page.addView(text("Kirim status HP, navigasi, dan notifikasi ke dashboard.", 14, COLOR_MUTED, false), margin(0, 0, 0, 18));

        LinearLayout statusCard = card(page);
        statusCard.addView(text("STATUS KONEKSI", 11, COLOR_MUTED, true));
        connectionText = text("Belum tersambung", 17, COLOR_WHITE, true);
        statusCard.addView(connectionText, margin(0, 7, 0, 0));
        LinearLayout connectRow = row(statusCard);
        Button connectButton = button("Cari & sambungkan", true);
        connectButton.setOnClickListener(v -> beginConnectFlow());
        connectRow.addView(connectButton, weight(1, 0, 8, 0, 0));
        Button disconnectButton = button("Putus", false);
        disconnectButton.setOnClickListener(v -> startServiceAction(CockpitBleService.ACTION_DISCONNECT, null));
        connectRow.addView(disconnectButton, weight(0, 0, 0, 0, 0));

        LinearLayout dataCard = card(page);
        dataCard.addView(text("DATA OTOMATIS", 11, COLOR_MUTED, true));
        batteryText = text("Baterai HP: --%    •    Jam: --:--:--", 15, COLOR_WHITE, true);
        dataCard.addView(batteryText, margin(0, 9, 0, 10));
        dataCard.addView(text("Suhu baterai HP dibaca otomatis dari sensor Android; ini bukan suhu lingkungan kendaraan.", 12, COLOR_MUTED, false));

        LinearLayout wallpaperCard = card(page);
        wallpaperCard.addView(text("UPLOAD WALLPAPER VIA BLUETOOTH", 11, COLOR_MUTED, true));
        wallpaperCard.addView(text("Pilih JPG maksimal 128 KB. Wallpaper lama tetap aman jika transfer gagal.", 12, COLOR_MUTED, false), margin(0, 8, 0, 10));
        Button uploadWallpaper = button("Pilih JPG & upload", true);
        uploadWallpaper.setOnClickListener(v -> chooseWallpaper());
        wallpaperCard.addView(uploadWallpaper);

        LinearLayout notificationsCard = card(page);
        notificationsCard.addView(text("NOTIFIKASI & NAVIGASI", 11, COLOR_MUTED, true));
        notificationAccessText = text("Akses notifikasi belum diperiksa", 14, COLOR_WHITE, false);
        notificationsCard.addView(notificationAccessText, margin(0, 8, 0, 10));
        notificationsCard.addView(text("Aktifkan Smart Cockpit di menu Akses notifikasi Android untuk meneruskan notifikasi WhatsApp.", 12, COLOR_MUTED, false));
        Button notificationButton = button("Aktifkan akses notifikasi", false);
        notificationButton.setOnClickListener(v -> openNotificationSettings());
        notificationsCard.addView(notificationButton, margin(0, 12, 0, 0));

        LinearLayout liveNavCard = card(page);
        liveNavCard.addView(text("NAVIGASI LIVE (GPS)", 11, COLOR_MUTED, true));
        liveNavCard.addView(text("Peta OpenStreetMap dan rute jalan gratis. Pilih tujuan di peta; GPS dan instruksi belokan nyata dikirim ke ESP32.", 12, COLOR_MUTED, false), margin(0, 8, 0, 8));
        Button openMapNav = button("Buka peta & pilih tujuan", true);
        openMapNav.setOnClickListener(v -> startActivity(new Intent(this, NavigationActivity.class)));
        liveNavCard.addView(openMapNav, margin(0, 0, 0, 10));
        liveNavText = text("Navigasi live belum aktif", 14, COLOR_WHITE, false);
        liveNavCard.addView(liveNavText, margin(0, 0, 0, 10));
        liveNavButton = button("Mulai navigasi live", true);
        liveNavButton.setOnClickListener(v -> toggleLiveNavigation());
        liveNavCard.addView(liveNavButton);

        LinearLayout testsCard = card(page);
        testsCard.addView(text("UJI KIRIM DATA", 11, COLOR_MUTED, true));
        LinearLayout testRow = row(testsCard);
        Button testWa = button("Tes notifikasi", false);
        testWa.setOnClickListener(v -> startServiceAction(CockpitBleService.ACTION_SEND_STATUS, "WA=Tes|Pesan uji dari HP"));
        testRow.addView(testWa, weight(1, 0, 8, 0, 0));
        TextView testNavInfo = text("Data navigasi demo dihapus agar tidak disangka arahan nyata.", 12, COLOR_MUTED, false);
        testsCard.addView(testNavInfo, margin(0, 8, 0, 0));

        logText = text("BLE langsung menghubungkan HP ke cockpit; upload wallpaper tidak memerlukan Wi-Fi.", 12, COLOR_MUTED, false);
        logText.setPadding(dp(2), dp(12), dp(2), dp(4));
        page.addView(logText);
        return scroll;
    }

    private void beginConnectFlow() {
        if (bluetoothAdapter == null) {
            toast("HP ini tidak mendukung Bluetooth LE");
            return;
        }
        if (!hasRequiredPermissions()) {
            requestPermissions(requiredPermissions(), REQUEST_BLE_PERMISSIONS);
            return;
        }
        try {
            if (!bluetoothAdapter.isEnabled()) {
                startActivityForResult(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE), REQUEST_ENABLE_BLUETOOTH);
                return;
            }
        } catch (SecurityException error) {
            toast("Izin Bluetooth connect belum diberikan");
            return;
        }
        startScan();
    }

    private String[] requiredPermissions() {
        List<String> permissions = new ArrayList<>();
        if (Build.VERSION.SDK_INT >= 31) {
            permissions.add(Manifest.permission.BLUETOOTH_SCAN);
            permissions.add(Manifest.permission.BLUETOOTH_CONNECT);
        }
        permissions.add(Manifest.permission.ACCESS_FINE_LOCATION);
        return permissions.toArray(new String[0]);
    }

    private boolean hasRequiredPermissions() {
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) return false;
        if (Build.VERSION.SDK_INT >= 31) {
            return checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) == PackageManager.PERMISSION_GRANTED
                    && checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED;
        }
        return true;
    }

    private void toggleLiveNavigation() {
        if (liveNavActive) {
            startServiceAction(CockpitBleService.ACTION_LIVE_NAV_STOP, null);
            liveNavActive = false;
            updateLiveNavUi("Navigasi live dihentikan");
            return;
        }
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] { Manifest.permission.ACCESS_FINE_LOCATION }, REQUEST_LOCATION_PERMISSIONS);
            return;
        }
        startServiceAction(CockpitBleService.ACTION_LIVE_NAV_START, null);
        liveNavActive = true;
        updateLiveNavUi("Mengirim posisi GPS ke cockpit…");
    }

    private void updateLiveNavUi(String message) {
        if (liveNavText != null) {
            liveNavText.setText(message);
            liveNavText.setTextColor(liveNavActive ? COLOR_GREEN : COLOR_WHITE);
        }
        if (liveNavButton != null) liveNavButton.setText(liveNavActive ? "Stop navigasi live" : "Mulai navigasi live");
    }

    @Override public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQUEST_BLE_PERMISSIONS) {
            if (hasRequiredPermissions()) beginConnectFlow();
            else toast("Izin Bluetooth & lokasi diperlukan untuk mencari cockpit");
        }
        if (requestCode == REQUEST_LOCATION_PERMISSIONS) {
            if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED) {
                toggleLiveNavigation();
            } else {
                toast("Izin lokasi diperlukan untuk navigasi live");
            }
        }
    }

    @Override protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_ENABLE_BLUETOOTH && resultCode == RESULT_OK) beginConnectFlow();
        if (requestCode == REQUEST_WALLPAPER_FILE && resultCode == RESULT_OK && data != null) {
            Uri uri = data.getData();
            if (uri != null) readAndUploadWallpaper(uri);
        }
    }

    private void chooseWallpaper() {
        Intent picker = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        picker.addCategory(Intent.CATEGORY_OPENABLE);
        picker.setType("image/jpeg");
        try {
            startActivityForResult(picker, REQUEST_WALLPAPER_FILE);
        } catch (RuntimeException error) {
            toast("Pemilih file tidak tersedia");
        }
    }

    private void readAndUploadWallpaper(Uri uri) {
        try (InputStream input = getContentResolver().openInputStream(uri);
             ByteArrayOutputStream output = new ByteArrayOutputStream()) {
            if (input == null) {
                toast("File JPG tidak bisa dibuka");
                return;
            }
            byte[] buffer = new byte[4096];
            int count;
            while ((count = input.read(buffer)) != -1) {
                if (output.size() + count > Protocol.WALLPAPER_MAX_BYTES) {
                    toast("Ukuran JPG maksimal 128 KB");
                    return;
                }
                output.write(buffer, 0, count);
            }
            byte[] image = output.toByteArray();
            if (image.length < 4 || image[0] != (byte) 0xFF || image[1] != (byte) 0xD8 ||
                    image[image.length - 2] != (byte) 0xFF || image[image.length - 1] != (byte) 0xD9) {
                toast("File bukan JPEG yang valid");
                return;
            }
            uploadWallpaper(image);
        } catch (IOException error) {
            toast("Gagal membaca JPG: " + error.getMessage());
        }
    }

    private void uploadWallpaper(byte[] image) {
        Intent intent = new Intent(this, CockpitBleService.class)
                .setAction(CockpitBleService.ACTION_UPLOAD_WALLPAPER)
                .putExtra(CockpitBleService.EXTRA_IMAGE, image);
        try {
            startService(intent);
            setConnectionState("File siap dikirim: " + image.length + " byte");
        } catch (RuntimeException error) {
            toast("Tidak bisa memulai upload BLE: " + error.getMessage());
        }
    }
    private void startScan() {
        stopScan();
        try {
            scanner = bluetoothAdapter.getBluetoothLeScanner();
            if (scanner == null) {
                setConnectionState("Bluetooth scanner tidak tersedia");
                return;
            }

            ScanSettings settings = new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_BALANCED).build();
            scanCallback = new ScanCallback() {
                @Override public void onScanResult(int callbackType, ScanResult result) {
                    if (result == null || result.getDevice() == null) return;
                    String name = "";
                    boolean serviceMatch = false;
                    try {
                        android.bluetooth.le.ScanRecord record = result.getScanRecord();
                        if (record != null) {
                            if (record.getDeviceName() != null) name = record.getDeviceName();
                            java.util.List<ParcelUuid> services = record.getServiceUuids();
                            serviceMatch = services != null && services.contains(new ParcelUuid(Protocol.SERVICE));
                        }
                        if (name.isEmpty() && result.getDevice().getName() != null) name = result.getDevice().getName();
                    } catch (SecurityException ignored) { }
                    boolean nameMatch = "SMART COCKPIT".equalsIgnoreCase(name) || "Smart Cockpit".equalsIgnoreCase(name);
                    if (!nameMatch && !serviceMatch) return;
                    stopScan();
                    setConnectionState("Menemukan " + (name.isEmpty() ? "Smart Cockpit" : name) + " — memulai koneksi…");
                    startServiceAction(CockpitBleService.ACTION_CONNECT, result.getDevice().getAddress());
                }

                @Override public void onScanFailed(int errorCode) {
                    setConnectionState("Scan BLE gagal: " + errorCode);
                }
            };
            scanner.startScan(java.util.Collections.emptyList(), settings, scanCallback);
            setConnectionState("Mencari Smart Cockpit…");
            handler.postDelayed(() -> {
                if (scanCallback != null) {
                    stopScan();
                    setConnectionState("Cockpit tidak ditemukan (nama/UUID BLE). Pastikan firmware ESP mengiklankan BLE.");
                }
            }, 15_000L);
        } catch (SecurityException error) {
            setConnectionState("Izin scan Bluetooth ditolak");
        }
    }

    private void stopScan() {
        if (scanner != null && scanCallback != null) {
            try { scanner.stopScan(scanCallback); } catch (SecurityException ignored) { }
        }
        scanCallback = null;
    }

    private void startServiceAction(String action, String payloadOrAddress) {
        Intent intent = new Intent(this, CockpitBleService.class).setAction(action);
        if (payloadOrAddress != null) {
            String key = CockpitBleService.ACTION_CONNECT.equals(action)
                    ? CockpitBleService.EXTRA_ADDRESS : CockpitBleService.EXTRA_PAYLOAD;
            intent.putExtra(key, payloadOrAddress);
        }
        try {
            if (Build.VERSION.SDK_INT >= 26 && CockpitBleService.ACTION_CONNECT.equals(action)) startForegroundService(intent);
            else startService(intent);
        } catch (RuntimeException error) {
            toast("Gagal menjalankan layanan BLE: " + error.getMessage());
        }
    }

    private void refreshPhoneData() {
        if (batteryText == null) return;
        int level = 0;
        BatteryManager manager = (BatteryManager) getSystemService(BATTERY_SERVICE);
        if (manager != null) level = manager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
        if (level < 0) level = 0;
        float temperature = PhoneTelemetry.batteryTemperatureC(this);
        String temp = Float.isNaN(temperature) ? "--.-°C" : String.format(Locale.US, "%.1f°C", temperature);
        batteryText.setText("Baterai: " + level + "%    •    Suhu: " + temp + "    •    " + Protocol.timeNow());
    }

    private void openNotificationSettings() {
        new AlertDialog.Builder(this)
                .setTitle("Aktifkan akses notifikasi")
                .setMessage("Android tidak menampilkan izin terpisah dari WhatsApp/Maps. Di halaman berikutnya, pilih Smart Cockpit notifications lalu aktifkan dan konfirmasi. Pastikan notifikasi WhatsApp dan Google Maps juga aktif.")
                .setNegativeButton("Nanti", null)
                .setPositiveButton("Buka Pengaturan", (dialog, which) -> {
                    try {
                        startActivity(new Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS));
                    } catch (RuntimeException error) {
                        toast("Pengaturan akses notifikasi tidak tersedia");
                    }
                })
                .show();
    }
    private void refreshNotificationAccess() {
        if (notificationAccessText == null) return;
        String enabled = Settings.Secure.getString(getContentResolver(), "enabled_notification_listeners");
        String component = new ComponentName(this, NotificationRelayService.class).flattenToString();
        boolean granted = enabled != null && enabled.contains(component);
        notificationAccessText.setText(granted
                ? "Akses notifikasi aktif — WhatsApp siap diteruskan"
                : "Akses notifikasi belum aktif");
        notificationAccessText.setTextColor(granted ? COLOR_GREEN : COLOR_WHITE);
    }

    private LinearLayout card(LinearLayout parent) {
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(16), dp(15), dp(16), dp(15));
        android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
        bg.setColor(COLOR_CARD);
        bg.setCornerRadius(dp(18));
        card.setBackground(bg);
        parent.addView(card, margin(0, 0, 0, 14));
        return card;
    }

    private LinearLayout row(LinearLayout parent) {
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        parent.addView(row, margin(0, 12, 0, 0));
        return row;
    }

    private Button button(String label, boolean primary) {
        Button button = new Button(this);
        button.setText(label);
        button.setAllCaps(false);
        button.setTextSize(14);
        button.setTextColor(primary ? COLOR_BG : COLOR_WHITE);
        button.setPadding(dp(12), dp(8), dp(12), dp(8));
        button.setBackgroundTintList(ColorStateList.valueOf(primary ? COLOR_CYAN : 0xFF263550));
        return button;
    }

    private TextView text(String value, int size, int color, boolean bold) {
        TextView view = new TextView(this);
        view.setText(value);
        view.setTextSize(size);
        view.setTextColor(color);
        if (bold) view.setTypeface(android.graphics.Typeface.DEFAULT, android.graphics.Typeface.BOLD);
        return view;
    }

    private LinearLayout.LayoutParams margin(int left, int top, int right, int bottom) {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        params.setMargins(dp(left), dp(top), dp(right), dp(bottom));
        return params;
    }

    private LinearLayout.LayoutParams weight(float weight, int left, int top, int right, int bottom) {
        LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
                weight == 0 ? LinearLayout.LayoutParams.WRAP_CONTENT : 0,
                LinearLayout.LayoutParams.WRAP_CONTENT, weight);
        params.setMargins(dp(left), dp(top), dp(right), dp(bottom));
        return params;
    }

    private int dp(float value) {
        return (int) (value * getResources().getDisplayMetrics().density + 0.5f);
    }

    private void setConnectionState(String value) {
        if (connectionText != null) connectionText.setText(value);
        if (logText != null) logText.setText(value);
    }

    private void toast(String message) {
        Toast.makeText(this, message, Toast.LENGTH_LONG).show();
    }
}
