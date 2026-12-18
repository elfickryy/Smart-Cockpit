package com.eltech.smartcockpit;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.BluetoothStatusCodes;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;

import java.nio.charset.StandardCharsets;
import java.util.Iterator;
import java.util.LinkedList;
import java.util.Locale;
import java.util.UUID;

public class CockpitBleService extends Service {
    public static final String ACTION_CONNECT = "com.eltech.smartcockpit.CONNECT";
    public static final String ACTION_DISCONNECT = "com.eltech.smartcockpit.DISCONNECT";
    public static final String ACTION_SEND_STATUS = "com.eltech.smartcockpit.SEND_STATUS";
    public static final String ACTION_SEND_NAV = "com.eltech.smartcockpit.SEND_NAV";
    public static final String ACTION_LIVE_NAV_START = "com.eltech.smartcockpit.LIVE_NAV_START";
    public static final String ACTION_LIVE_NAV_STOP = "com.eltech.smartcockpit.LIVE_NAV_STOP";
    public static final String ACTION_UPLOAD_WALLPAPER = "com.eltech.smartcockpit.UPLOAD_WALLPAPER";
    public static final String ACTION_UPLOAD_MAP_FRAME = "com.eltech.smartcockpit.UPLOAD_MAP_FRAME";
    public static final String ACTION_STATE = "com.eltech.smartcockpit.STATE";
    public static final String EXTRA_ADDRESS = "address";
    public static final String EXTRA_PAYLOAD = "payload";
    public static final String EXTRA_STATE = "state";
    public static final String EXTRA_IMAGE = "image";

    private static final String TAG = "CockpitBLE";
    private static final String CHANNEL_ID = "cockpit_ble";
    private static final int NOTIFICATION_ID = 412;
    private static final long STATUS_INTERVAL_MS = 30_000L;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final LinkedList<PendingGattOperation> writeQueue = new LinkedList<>();
    private BluetoothGatt gatt;
    private BluetoothGattCharacteristic statusCharacteristic;
    private BluetoothGattCharacteristic navigationCharacteristic;
    private BluetoothGattCharacteristic wallpaperTransferCharacteristic;
    private int negotiatedMtu = 23;
    private int wallpaperChunksTotal;
    private int wallpaperChunksCompleted;
    private int wallpaperLastReportedPercent;
    private long wallpaperTransferStartedAt;
    private boolean foregroundStarted;
    private boolean serviceReady;
    private boolean writeInFlight;
    private String currentAddress = "";
    private LiveNavigationProvider liveNavigation;

    @Override public void onCreate() {
        super.onCreate();
        createNotificationChannel();
    }

    private final Runnable periodicStatus = new Runnable() {
        @Override public void run() {
            if (serviceReady) enqueueWrite(Protocol.STATUS, buildStatusPayload());
            if (serviceReady) mainHandler.postDelayed(this, STATUS_INTERVAL_MS);
        }
    };



    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent == null ? null : intent.getAction();
        if (ACTION_DISCONNECT.equals(action)) {
            disconnectAndStop();
            return START_NOT_STICKY;
        }
        if (ACTION_CONNECT.equals(action)) {
            ensureForeground();
            String address = intent.getStringExtra(EXTRA_ADDRESS);
            if (address != null && !address.isEmpty()) connect(address);
            return START_NOT_STICKY;
        }
        if (ACTION_UPLOAD_WALLPAPER.equals(action)) {
            byte[] image = intent.getByteArrayExtra(EXTRA_IMAGE);
            if (image != null) beginWallpaperUpload(image);
            else publishState("File wallpaper kosong");
            return START_NOT_STICKY;
        }
        if (ACTION_UPLOAD_MAP_FRAME.equals(action)) {
            byte[] image = intent.getByteArrayExtra(EXTRA_IMAGE);
            if (image != null) beginMapFrameUpload(image);
            return START_NOT_STICKY;
        }
        if (ACTION_SEND_STATUS.equals(action)) {
            String payload = intent.getStringExtra(EXTRA_PAYLOAD);
            if (payload != null) enqueueWrite(Protocol.STATUS, payload);
            return START_NOT_STICKY;
        }
        if (ACTION_SEND_NAV.equals(action)) {
            String payload = intent.getStringExtra(EXTRA_PAYLOAD);
            if (payload != null) enqueueWrite(Protocol.NAVIGATION, payload);
            return START_NOT_STICKY;
        }
        if (ACTION_LIVE_NAV_START.equals(action)) {
            if (!foregroundStarted) ensureForeground();
            startLiveNavigation();
            return START_NOT_STICKY;
        }
        if (ACTION_LIVE_NAV_STOP.equals(action)) {
            stopLiveNavigation(true);
            return START_NOT_STICKY;
        }
        return START_NOT_STICKY;
    }

    /** Start streaming real GPS/compass state to the cockpit (leaving Maps mode ON). */
    private void startLiveNavigation() {
        if (liveNavigation == null) {
            liveNavigation = new LiveNavigationProvider(this, new LiveNavigationProvider.Callback() {
                @Override public void onLiveNavigationPayload(String payload) {
                    enqueueWrite(Protocol.NAVIGATION, payload);
                }
                @Override public void onLiveNavigationStopped(String message) {
                    publishState(message);
                    stopLiveNavigation(false);
                }
            });
        }
        String status = liveNavigation.start();
        publishState(status);
        if (liveNavigation.isActive()) {
            // Force the cockpit into live map mode; the first fixes follow.
            enqueueWrite(Protocol.NAVIGATION, "NAV=ON");
        }
    }

    private void stopLiveNavigation(boolean sendMapOff) {
        if (liveNavigation != null) liveNavigation.stop();
        if (sendMapOff) enqueueWrite(Protocol.NAVIGATION, "NAV=OFF");
    }



    private void connect(String address) {
        if (address.equals(currentAddress) && gatt != null) return;
        closeGatt();
        currentAddress = address;
        publishState("Menghubungkan BLE ke " + address + "…");
        try {
            BluetoothManager manager = (BluetoothManager) getSystemService(Context.BLUETOOTH_SERVICE);
            BluetoothAdapter adapter = manager == null ? null : manager.getAdapter();
            if (adapter == null) {
                publishState("Bluetooth tidak tersedia di HP");
                stopSelf();
                return;
            }
            BluetoothDevice device = adapter.getRemoteDevice(address);
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                gatt = device.connectGatt(this, false, gattCallback, BluetoothDevice.TRANSPORT_LE);
            } else {
                gatt = device.connectGatt(this, false, gattCallback);
            }
            if (gatt == null) {
                publishState("Gagal memulai koneksi BLE");
                stopSelf();
            }
        } catch (SecurityException | IllegalArgumentException error) {
            publishState("Izin BLE belum tersedia: " + error.getMessage());
            stopSelf();
        }
    }

    private final BluetoothGattCallback gattCallback = new BluetoothGattCallback() {
        @Override public void onConnectionStateChange(BluetoothGatt callbackGatt, int status, int newState) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                publishState("BLE gagal, status " + status);
                closeGatt();
                return;
            }
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                gatt = callbackGatt;
                publishState("BLE tersambung; mencari service cockpit…");
                try {
                    callbackGatt.discoverServices();
                } catch (SecurityException error) {
                    publishState("Izin Bluetooth connect ditolak");
                }
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                publishState("BLE terputus");
                serviceReady = false;
                statusCharacteristic = null;
                navigationCharacteristic = null;
            wallpaperTransferCharacteristic = null;
                writeQueue.clear();
                writeInFlight = false;
                closeGatt();
            }
        }

        @Override public void onServicesDiscovered(BluetoothGatt callbackGatt, int status) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                publishState("Gagal membaca service BLE: " + status);
                return;
            }
            BluetoothGattService service = callbackGatt.getService(Protocol.SERVICE);
            if (service == null) {
                publishState("Service Smart Cockpit tidak ditemukan");
                return;
            }
            statusCharacteristic = service.getCharacteristic(Protocol.STATUS);
            navigationCharacteristic = service.getCharacteristic(Protocol.NAVIGATION);
            wallpaperTransferCharacteristic = service.getCharacteristic(Protocol.WALLPAPER_TRANSFER);
            if (statusCharacteristic == null || navigationCharacteristic == null) {
                publishState("Characteristic status/nav tidak lengkap");
                return;
            }
            publishState("Service cockpit ditemukan; negosiasi MTU…");
            try {
                if (!callbackGatt.requestMtu(247)) markReady();
            } catch (SecurityException error) {
                publishState("Gagal meminta MTU BLE");
                markReady();
            }
        }

        @Override public void onMtuChanged(BluetoothGatt callbackGatt, int mtu, int status) {
            negotiatedMtu = status == BluetoothGatt.GATT_SUCCESS ? mtu : 23;
            publishState(status == BluetoothGatt.GATT_SUCCESS
                    ? "BLE siap (MTU " + mtu + ")"
                    : "BLE siap (MTU default)");
            markReady();
        }

        @Override public void onCharacteristicWrite(BluetoothGatt callbackGatt,
                BluetoothGattCharacteristic characteristic, int status) {
            mainHandler.post(() -> {
                PendingGattOperation completed = writeQueue.pollFirst();
                writeInFlight = false;
                if (status != BluetoothGatt.GATT_SUCCESS) {
                    publishState("Write BLE gagal: " + status);
                } else if (completed != null && completed.wallpaperChunk && wallpaperChunksTotal > 0) {
                    wallpaperChunksCompleted++;
                    int percent = wallpaperChunksCompleted * 100 / wallpaperChunksTotal;
                    if (percent >= wallpaperLastReportedPercent + 5 || percent == 100) {
                        wallpaperLastReportedPercent = percent;
                        publishState("Mengirim gambar BLE… " + percent + "%");
                    }
                }
                pumpWrites();
            });
        }

        @Override public void onCharacteristicRead(BluetoothGatt callbackGatt,
                BluetoothGattCharacteristic characteristic, int status) {
            finishCharacteristicRead(characteristic, characteristic.getValue(), status);
        }

        @Override public void onCharacteristicRead(BluetoothGatt callbackGatt,
                BluetoothGattCharacteristic characteristic, byte[] value, int status) {
            finishCharacteristicRead(characteristic, value, status);
        }
    };

    private void markReady() {
        serviceReady = true;
        publishState("BLE tersambung ke Smart Cockpit");
        enqueueWrite(Protocol.STATUS, buildStatusPayload());
        mainHandler.removeCallbacks(periodicStatus);
        mainHandler.postDelayed(periodicStatus, STATUS_INTERVAL_MS);
    }

    private String buildStatusPayload() {
        int battery = -1;
        try {
            BatteryManager manager = (BatteryManager) getSystemService(BATTERY_SERVICE);
            if (manager != null) battery = manager.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
        } catch (RuntimeException ignored) { }
        if (battery < 0 || battery > 100) battery = 0;

        StringBuilder payload = new StringBuilder("BAT=")
                .append(battery)
                .append(";TIME=")
                .append(Protocol.timeNow());
        payload.append(PhoneTelemetry.temperatureField(this));
        return payload.toString();
    }

    private void enqueueWrite(UUID characteristicId, String payload) {
        if (payload == null) return;
        byte[] bytes = payload.getBytes(StandardCharsets.UTF_8);
        if (bytes.length > 240) {
            publishState("Data terlalu panjang untuk BLE (" + bytes.length + " byte)");
            return;
        }
        mainHandler.post(() -> {
            if (!serviceReady || gatt == null) {
                publishState("Data belum dikirim: BLE belum tersambung");
                return;
            }
            PendingGattOperation operation = new PendingGattOperation(characteristicId, bytes, false, false);
            if (Protocol.NAVIGATION.equals(characteristicId)) {
                // Guidance must not wait behind ~100 map-frame chunks, and only the
                // newest guidance payload matters. The queue head may be the write
                // already in flight, so keep it and insert right behind it.
                PendingGattOperation inFlight = writeInFlight ? writeQueue.peekFirst() : null;
                Iterator<PendingGattOperation> iterator = writeQueue.iterator();
                while (iterator.hasNext()) {
                    PendingGattOperation queued = iterator.next();
                    if (queued != inFlight && Protocol.NAVIGATION.equals(queued.characteristicId)) {
                        iterator.remove();
                    }
                }
                if (inFlight != null && !writeQueue.isEmpty()) writeQueue.add(1, operation);
                else writeQueue.addFirst(operation);
            } else {
                writeQueue.addLast(operation);
            }
            pumpWrites();
        });
    }

    private void beginWallpaperUpload(byte[] image) { beginImageUpload(image, false); }

    private void beginMapFrameUpload(byte[] image) { beginImageUpload(image, true); }

    private void beginImageUpload(byte[] image, boolean mapFrame) {
        int maxBytes = mapFrame ? 28 * 1024 : Protocol.WALLPAPER_MAX_BYTES;
        if (image.length < 4 || image.length > maxBytes ||
                image[0] != (byte) 0xFF || image[1] != (byte) 0xD8 ||
                image[image.length - 2] != (byte) 0xFF || image[image.length - 1] != (byte) 0xD9) {
            publishState(mapFrame ? "Citra peta tidak valid" : "Pilih JPG valid maksimal 128 KB");
            return;
        }
        mainHandler.post(() -> {
            if (!serviceReady || gatt == null) {
                publishState("Sambungkan BLE sebelum upload wallpaper");
                return;
            }
            if (mapFrame) {
                for (PendingGattOperation queued : writeQueue) {
                    if (queued.mapFrame) return; // previous frame still sending; drop this stale one
                }
            }
            if (wallpaperTransferCharacteristic == null) {
                publishState("Firmware ESP belum mendukung upload wallpaper BLE; update firmware dulu");
                return;
            }
            try { gatt.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH); } catch (SecurityException ignored) { }
            int chunkSize = Math.max(1, Math.min(241, negotiatedMtu - 6));
            wallpaperChunksTotal = (image.length + chunkSize - 1) / chunkSize;
            wallpaperChunksCompleted = 0;
            wallpaperLastReportedPercent = 0;
            wallpaperTransferStartedAt = SystemClock.elapsedRealtime();

            byte[] start = new byte[] {
                    mapFrame ? Protocol.MAP_FRAME_START : Protocol.WALLPAPER_START,
                    (byte) image.length,
                    (byte) (image.length >>> 8),
                    (byte) (image.length >>> 16),
                    (byte) (image.length >>> 24)
            };
            writeQueue.addLast(new PendingGattOperation(Protocol.WALLPAPER_TRANSFER, start, false, false, mapFrame));
            int offset = 0;
            int sequence = 0;
            while (offset < image.length) {
                int count = Math.min(chunkSize, image.length - offset);
                byte[] packet = new byte[count + 3];
                packet[0] = mapFrame ? Protocol.MAP_FRAME_DATA : Protocol.WALLPAPER_DATA;
                packet[1] = (byte) sequence;
                packet[2] = (byte) (sequence >>> 8);
                System.arraycopy(image, offset, packet, 3, count);
                writeQueue.addLast(new PendingGattOperation(Protocol.WALLPAPER_TRANSFER, packet, false, true, mapFrame));
                offset += count;
                sequence++;
            }
            writeQueue.addLast(new PendingGattOperation(Protocol.WALLPAPER_TRANSFER,
                    new byte[] { mapFrame ? Protocol.MAP_FRAME_END : Protocol.WALLPAPER_END }, false, false, mapFrame));
            writeQueue.addLast(new PendingGattOperation(Protocol.WALLPAPER_TRANSFER, new byte[0], true, false, mapFrame));
            publishState((mapFrame ? "Mengirim peta OSM ke ESP32 (" : "Mulai upload wallpaper (") + image.length + " byte)…");
            pumpWrites();
        });
    }

    private void finishCharacteristicRead(BluetoothGattCharacteristic characteristic, byte[] value, int status) {
        mainHandler.post(() -> {
            PendingGattOperation completed = writeQueue.pollFirst();
            writeInFlight = false;
            if (status != BluetoothGatt.GATT_SUCCESS || characteristic == null || value == null) {
                publishState("Gagal membaca hasil upload dari ESP32");
            } else if (Protocol.WALLPAPER_TRANSFER.equals(characteristic.getUuid())) {
                String result = new String(value, StandardCharsets.UTF_8);
                if (result.startsWith("MAPOK:")) {
                    long elapsedMs = Math.max(1, SystemClock.elapsedRealtime() - wallpaperTransferStartedAt);
                    publishState("Peta OSM ESP32 diperbarui (" + result.substring(6) + " byte, " + String.format(Locale.US, "%.1f", elapsedMs / 1000.0) + " dtk)");
                    requestBalancedConnectionPriority();
                    pumpWrites();
                    return;
                }
                if (result.startsWith("OK:")) {
                    long elapsedMs = Math.max(1, SystemClock.elapsedRealtime() - wallpaperTransferStartedAt);
                    publishState("Wallpaper tersimpan (" + result.substring(3) + " byte, " + String.format(Locale.US, "%.1f", elapsedMs / 1000.0) + " dtk)");
                }
                else publishState("Upload wallpaper gagal: " + result);
            }
            requestBalancedConnectionPriority();
            pumpWrites();
        });
    }

    private void requestBalancedConnectionPriority() {
        if (gatt == null) return;
        try { gatt.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_BALANCED); } catch (SecurityException ignored) { }
    }

    private void pumpWrites() {
        if (writeInFlight || writeQueue.isEmpty() || gatt == null || !serviceReady) return;
        PendingGattOperation pending = writeQueue.peekFirst();
        BluetoothGattService service = gatt.getService(Protocol.SERVICE);
        BluetoothGattCharacteristic characteristic = service == null ? null : service.getCharacteristic(pending.characteristicId);
        if (characteristic == null) {
            writeQueue.removeFirst();
            publishState("Characteristic BLE tidak ditemukan");
            pumpWrites();
            return;
        }
        boolean started = false;
        writeInFlight = true;
        try {
            if (pending.read) {
                started = gatt.readCharacteristic(characteristic);
            } else if (Build.VERSION.SDK_INT >= 33) {
                int writeType = pending.wallpaperChunk
                        ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
                        : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;
                int result = gatt.writeCharacteristic(characteristic, pending.value, writeType);
                started = result == BluetoothStatusCodes.SUCCESS;
            } else {
                characteristic.setWriteType(pending.wallpaperChunk
                        ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
                        : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT);
                characteristic.setValue(pending.value);
                started = gatt.writeCharacteristic(characteristic);
            }
        } catch (SecurityException error) {
            publishState("Izin BLE ditolak saat transfer");
        }
        if (!started) {
            if (pending.read) requestBalancedConnectionPriority();
            writeInFlight = false;
            if (!writeQueue.isEmpty()) writeQueue.removeFirst();
            publishState(pending.read ? "HP gagal membaca status upload" : "HP menolak operasi BLE");
            mainHandler.postDelayed(this::pumpWrites, 80);
        }
    }

    private void ensureForeground() {
        Notification notification = buildNotification("Menghubungkan ke Smart Cockpit…");
        if (Build.VERSION.SDK_INT >= 29) {
            int type = ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE;
            if (Build.VERSION.SDK_INT >= 30) type |= ServiceInfo.FOREGROUND_SERVICE_TYPE_LOCATION;
            startForeground(NOTIFICATION_ID, notification, type);
        } else if (!foregroundStarted) {
            startForeground(NOTIFICATION_ID, notification);
        }
        foregroundStarted = true;
    }

    private Notification buildNotification(String text) {
        Intent openApp = new Intent(this, MainActivity.class);
        PendingIntent pendingIntent = PendingIntent.getActivity(this, 0, openApp,
                PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_IMMUTABLE);
        return new Notification.Builder(this, CHANNEL_ID)
                .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
                .setContentTitle("Smart Cockpit")
                .setContentText(text)
                .setContentIntent(pendingIntent)
                .setOngoing(true)
                .setCategory(Notification.CATEGORY_SERVICE)
                .build();
    }

    private void createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= 26) {
            NotificationChannel channel = new NotificationChannel(CHANNEL_ID,
                    "Smart Cockpit BLE", NotificationManager.IMPORTANCE_LOW);
            channel.setDescription("Status koneksi BLE ke dashboard kendaraan");
            NotificationManager manager = getSystemService(NotificationManager.class);
            if (manager != null) manager.createNotificationChannel(channel);
        }
    }

    private void publishState(String state) {
        Intent update = new Intent(ACTION_STATE).setPackage(getPackageName());
        update.putExtra(EXTRA_STATE, state);
        sendBroadcast(update);
        if (foregroundStarted) {
            NotificationManager manager = getSystemService(NotificationManager.class);
            if (manager != null) manager.notify(NOTIFICATION_ID, buildNotification(state));
        }
        Log.i(TAG, state);
    }

    private void disconnectAndStop() {
        mainHandler.removeCallbacks(periodicStatus);
        serviceReady = false;
        closeGatt();
        writeQueue.clear();
        writeInFlight = false;
        if (foregroundStarted) {
            stopForeground(STOP_FOREGROUND_REMOVE);
            foregroundStarted = false;
        }
        publishState("Terputus dari cockpit");
        stopSelf();
    }

    private void closeGatt() {
        BluetoothGatt oldGatt = gatt;
        gatt = null;
        serviceReady = false;
        statusCharacteristic = null;
        navigationCharacteristic = null;
        if (oldGatt != null) {
            try { oldGatt.disconnect(); } catch (SecurityException ignored) { }
            try { oldGatt.close(); } catch (SecurityException ignored) { }
        }
    }

    @Override public void onDestroy() {
        mainHandler.removeCallbacksAndMessages(null);
        closeGatt();
        writeQueue.clear();
        super.onDestroy();
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    private static final class PendingGattOperation {
        final UUID characteristicId;
        final byte[] value;
        final boolean read;
        final boolean wallpaperChunk;
        final boolean mapFrame;
        PendingGattOperation(UUID characteristicId, byte[] value, boolean read, boolean wallpaperChunk) {
            this(characteristicId, value, read, wallpaperChunk, false);
        }
        PendingGattOperation(UUID characteristicId, byte[] value, boolean read, boolean wallpaperChunk, boolean mapFrame) {
            this.characteristicId = characteristicId;
            this.value = value;
            this.read = read;
            this.wallpaperChunk = wallpaperChunk;
            this.mapFrame = mapFrame;
        }
    }
}
