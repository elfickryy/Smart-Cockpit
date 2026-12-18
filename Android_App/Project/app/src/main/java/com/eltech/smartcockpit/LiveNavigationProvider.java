package com.eltech.smartcockpit;

import android.Manifest;
import android.annotation.SuppressLint;
import android.content.Context;
import android.content.pm.PackageManager;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Looper;

import java.util.Locale;

/**
 * Streams real GPS position, speed, and course over ground to the cockpit.
 * Route instructions and the Google Maps screen are not inferred here; use
 * the explicit screen-mirroring mode for the actual Maps display.
 *
 * <p>
 * The payload is compact ASCII so it survives a 20-byte BLE MTU, e.g.
 * {@code NAV=ON;LAT=-6.208800;LON=106.845600;SPD=42;HDG=135;ACC=6}.
 * </p>
 *
 * <p>
 * The course bearing is available only while moving; it is not a compass
 * heading and is reported as unknown when GPS cannot provide it.
 * </p>
 */
final class LiveNavigationProvider implements LocationListener {
    private static final long MIN_TIME_MS = 1000L;

    private final Context context;
    private final LocationManager locationManager;
    private final Callback callback;

    private boolean active;
    private long lastSendAt;


    interface Callback {
        void onLiveNavigationPayload(String payload);

        void onLiveNavigationStopped(String message);
    }

    LiveNavigationProvider(Context context, Callback callback) {
        this.context = context.getApplicationContext();
        this.locationManager = (LocationManager) context.getSystemService(Context.LOCATION_SERVICE);
        this.callback = callback;
    }

    boolean hasLocationPermission() {
        if (Build.VERSION.SDK_INT >= 31) {
            return context
                    .checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
        }
        return context
                .checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    synchronized boolean isActive() {
        return active;
    }

    /** Start receiving real GPS updates and pushing them to the cockpit. */
    synchronized String start() {
        if (locationManager == null)
            return "GPS tidak tersedia di HP ini";
        if (!hasLocationPermission())
            return "Izin lokasi belum diberikan";
        stopInternal();
        active = true;
        lastSendAt = 0;

        boolean started = false;
        try {
            if (locationManager.isProviderEnabled(LocationManager.GPS_PROVIDER)) {
                startProvider(LocationManager.GPS_PROVIDER, 1000L, 0f);
                started = true;
            }
            if (locationManager.isProviderEnabled(LocationManager.NETWORK_PROVIDER)) {
                startProvider(LocationManager.NETWORK_PROVIDER, 2000L, 0f);
                started = true;
            }
        } catch (SecurityException error) {
            active = false;
            return "Izin lokasi ditolak";
        }
        if (!started) {
            active = false;
            return "GPS/lokasi HP tidak aktif";
        }
        return "Navigasi live aktif — menunggu sinyal GPS…";
    }

    @SuppressLint("MissingPermission")
    private void startProvider(String provider, long intervalMs, float minDistance) {
        try {
            locationManager.requestLocationUpdates(provider, intervalMs, minDistance, this, Looper.getMainLooper());
            Location last = locationManager.getLastKnownLocation(provider);
            if (last != null)
                onLocationChanged(last);
        } catch (IllegalArgumentException | SecurityException ignored) {
        }
    }

    synchronized void stop() {
        if (!active)
            return;
        stopInternal();
    }

    private void stopInternal() {
        active = false;
        if (locationManager != null) {
            try {
                locationManager.removeUpdates(this);
            } catch (SecurityException ignored) {
            }
        }
    }

    @Override
    public void onLocationChanged(Location location) {
        if (location == null)
            return;
        synchronized (this) {
            if (!active)
                return;
            long now = System.currentTimeMillis();
            if (now - lastSendAt < 900L)
                return;
            lastSendAt = now;
            emit(location);
        }
    }

    private void emit(Location location) {
        final String payload = buildPayload(location);
        if (callback != null)
            callback.onLiveNavigationPayload(payload);
    }

    private String buildPayload(Location location) {
        double lat = location.getLatitude();
        double lon = location.getLongitude();
        float speedMps = location.hasSpeed() ? location.getSpeed() : -1f;
        int speedKmh = speedMps < 0 ? -1 : Math.round(speedMps * 3.6f);
        float bearing = location.hasBearing() && speedMps >= 1.0f ? location.getBearing() : Float.NaN;
        int heading = Float.isNaN(bearing) ? -1 : Math.round((bearing + 360f) % 360f);
        float accuracy = location.hasAccuracy() ? location.getAccuracy() : -1f;

        StringBuilder payload = new StringBuilder("NAV=ON");
        payload.append(";LAT=").append(String.format(Locale.US, "%.6f", lat));
        payload.append(";LON=").append(String.format(Locale.US, "%.6f", lon));
        payload.append(";SPD=").append(speedKmh);
        payload.append(";HDG=").append(heading);
        if (accuracy >= 0)
            payload.append(";ACC=").append(Math.round(accuracy));
        return payload.toString();
    }

    @Override
    public void onProviderDisabled(String provider) {
        // Keep other provider running; stop if none remains enabled.
        try {
            if (locationManager != null && !locationManager.isProviderEnabled(LocationManager.GPS_PROVIDER)
                    && !locationManager.isProviderEnabled(LocationManager.NETWORK_PROVIDER)) {
                synchronized (this) {
                    active = false;
                }
                if (callback != null)
                    callback.onLiveNavigationStopped("GPS HP dimatikan");
            }
        } catch (RuntimeException ignored) {
        }
    }

    @Override
    public void onProviderEnabled(String provider) {
    }

    @Override
    public void onStatusChanged(String provider, int status, Bundle extras) {
    }
}
