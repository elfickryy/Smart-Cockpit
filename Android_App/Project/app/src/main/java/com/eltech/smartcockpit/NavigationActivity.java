package com.eltech.smartcockpit;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Rect;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Bundle;
import android.os.Looper;
import android.os.Handler;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONObject;
import org.maplibre.android.MapLibre;
import org.maplibre.android.camera.CameraPosition;
import org.maplibre.android.geometry.LatLng;
import org.maplibre.android.maps.MapLibreMap;
import org.maplibre.android.maps.MapView;
import org.maplibre.android.maps.OnMapReadyCallback;
import org.maplibre.android.maps.Style;
import org.maplibre.android.annotations.Icon;
import org.maplibre.android.annotations.IconFactory;
import org.maplibre.android.annotations.Marker;
import org.maplibre.android.annotations.MarkerOptions;
import org.maplibre.android.annotations.Polyline;
import org.maplibre.android.annotations.PolylineOptions;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.List;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** OSM basemap with actual GPS fixes and OSRM turn-by-turn route steps. */
public final class NavigationActivity extends Activity implements OnMapReadyCallback, LocationListener {
    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private MapView mapView;
    private MapLibreMap map;
    private LocationManager locations;
    private Location current;
    private LatLng destination;
    private Marker destinationMarker;
    private Marker positionMarker;
    private Polyline routeCasing;
    private Polyline routeLine;
    private Icon positionIcon;
    private TextView instruction;
    private Button startButton;
    private boolean navigating;
    private boolean routeLoading;
    private boolean cameraCentered;
    private List<Step> steps = new ArrayList<>();
    private int activeStep;
    private int offRouteFixes;
    private long lastRerouteAt;
    private long lastBleAt;
    private long lastMapFrameAt;
    private boolean mapFrameInProgress;
    private boolean activityVisible;
    private final Runnable mapFrameTicker = new Runnable() {
        @Override public void run() {
            if (!navigating || !activityVisible) return;
            requestMapFrame();
            mainHandler.postDelayed(this, 3_000L);
        }
    };

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        MapLibre.getInstance(this);
        locations = (LocationManager) getSystemService(LOCATION_SERVICE);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setBackgroundColor(Color.rgb(10, 16, 32));
        instruction = new TextView(this);
        instruction.setText("Peta OSM • ketuk lama untuk memilih tujuan");
        instruction.setTextColor(Color.WHITE);
        instruction.setTextSize(15);
        instruction.setGravity(Gravity.CENTER_VERTICAL);
        instruction.setPadding(18, 8, 18, 8);
        page.addView(instruction, new LinearLayout.LayoutParams(-1, dp(54)));
        mapView = new MapView(this);
        page.addView(mapView, new LinearLayout.LayoutParams(-1, 0, 1));
        startButton = new Button(this);
        startButton.setText("Pilih tujuan di peta");
        startButton.setOnClickListener(v -> {
            if (navigating) stopNavigation(); else requestRoute();
        });
        page.addView(startButton, new LinearLayout.LayoutParams(-1, dp(56)));
        setContentView(page);
        mapView.onCreate(state);
        mapView.getMapAsync(this);
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED) startLocation();
        else requestPermissions(new String[]{Manifest.permission.ACCESS_FINE_LOCATION}, 71);
    }

    private int dp(int value) { return Math.round(value * getResources().getDisplayMetrics().density); }

    @SuppressLint("MissingPermission")
    private void startLocation() {
        if (locations == null || checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) return;
        try {
            if (locations.isProviderEnabled(LocationManager.GPS_PROVIDER)) locations.requestLocationUpdates(LocationManager.GPS_PROVIDER, 1000, 0, this, Looper.getMainLooper());
            if (locations.isProviderEnabled(LocationManager.NETWORK_PROVIDER)) locations.requestLocationUpdates(LocationManager.NETWORK_PROVIDER, 2000, 0, this, Looper.getMainLooper());
            Location last = locations.getLastKnownLocation(LocationManager.GPS_PROVIDER);
            if (last == null) last = locations.getLastKnownLocation(LocationManager.NETWORK_PROVIDER);
            if (last != null) onLocationChanged(last);
        } catch (Exception ignored) { }
    }

    @Override public void onMapReady(MapLibreMap ready) {
        map = ready;
        map.setStyle(new Style.Builder().fromUri("https://tiles.openfreemap.org/styles/positron"), style -> {
            if (current != null) {
                map.setCameraPosition(new CameraPosition.Builder().target(new LatLng(current.getLatitude(), current.getLongitude())).zoom(15).build());
                cameraCentered = true;
            }
            if (current != null) ensurePositionMarker(new LatLng(current.getLatitude(), current.getLongitude()));
            map.addOnMapLongClickListener(point -> { setDestination(point); return true; });
            map.addOnMapClickListener(point -> { if (!navigating) setDestination(point); return true; });
        });
    }

    private void setDestination(LatLng point) {
        destination = point;
        if (map == null) return;
        if (destinationMarker != null) map.removeMarker(destinationMarker);
        destinationMarker = map.addMarker(new MarkerOptions().position(point).title("Tujuan"));
        instruction.setText(String.format(Locale.getDefault(), "Tujuan dipilih • %.5f, %.5f", point.getLatitude(), point.getLongitude()));
        startButton.setText("Hitung rute dari GPS");
    }

    private void requestRoute() {
        if (destination == null) { toast("Ketuk peta untuk memilih tujuan"); return; }
        if (current == null) { toast("Menunggu lokasi GPS HP"); return; }
        if (routeLoading) return;
        routeLoading = true;
        startButton.setEnabled(false);
        instruction.setText("Menghitung rute jalan…");
        final double fromLat = current.getLatitude(), fromLon = current.getLongitude();
        final double toLat = destination.getLatitude(), toLon = destination.getLongitude();
        worker.execute(() -> {
            try {
                String address = "https://router.project-osrm.org/route/v1/driving/" + fromLon + "," + fromLat + ";" + toLon + "," + toLat + "?overview=full&geometries=geojson&steps=true";
                HttpURLConnection connection = (HttpURLConnection) new URL(address).openConnection();
                connection.setConnectTimeout(15000); connection.setReadTimeout(20000); connection.setRequestProperty("User-Agent", "SmartCockpit/1.0 (Android OSM navigation)");
                StringBuilder body = new StringBuilder();
                try (BufferedReader reader = new BufferedReader(new InputStreamReader(connection.getInputStream()))) { String line; while ((line = reader.readLine()) != null) body.append(line); }
                connection.disconnect();
                JSONObject route = new JSONObject(body.toString()).getJSONArray("routes").getJSONObject(0);
                JSONArray coords = route.getJSONObject("geometry").getJSONArray("coordinates");
                ArrayList<LatLng> line = new ArrayList<>();
                for (int i = 0; i < coords.length(); i++) { JSONArray c = coords.getJSONArray(i); line.add(new LatLng(c.getDouble(1), c.getDouble(0))); }
                ArrayList<Step> parsed = new ArrayList<>();
                JSONArray legs = route.getJSONArray("legs");
                for (int l = 0; l < legs.length(); l++) {
                    JSONArray routeSteps = legs.getJSONObject(l).getJSONArray("steps");
                    for (int i = 0; i < routeSteps.length(); i++) parsed.add(Step.parse(routeSteps.getJSONObject(i)));
                }
                runOnUiThread(() -> applyRoute(line, parsed));
            } catch (Exception error) {
                runOnUiThread(() -> { routeLoading = false; startButton.setEnabled(true); instruction.setText("Rute gagal dimuat. Periksa internet lalu coba lagi."); });
            }
        });
    }

    private void applyRoute(List<LatLng> line, List<Step> parsed) {
        routeLoading = false; startButton.setEnabled(true);
        if (map == null || line.isEmpty() || parsed.isEmpty()) { instruction.setText("Tidak ada rute jalan untuk tujuan ini"); return; }
        if (routeCasing != null) map.removePolyline(routeCasing);
        if (routeLine != null) map.removePolyline(routeLine);
        // Wide casing + blue core: the snapshot is downscaled to 240 px for the
        // cockpit, so phone-scale widths would shrink to a hairline there.
        routeCasing = map.addPolyline(new PolylineOptions().addAll(line).color(Color.WHITE).width(26));
        routeLine = map.addPolyline(new PolylineOptions().addAll(line).color(Color.rgb(26, 115, 232)).width(18));
        steps = parsed; activeStep = 0; offRouteFixes = 0; navigating = true;
        startButton.setText("Hentikan navigasi");
        updateGuidance(current, true);
        mainHandler.removeCallbacks(mapFrameTicker);
        mainHandler.postDelayed(mapFrameTicker, 1200L);
    }

    @Override public void onLocationChanged(Location location) {
        if (location == null) return;
        current = location;
        if (map != null && map.getStyle() != null) {
            LatLng position = new LatLng(location.getLatitude(), location.getLongitude());
            ensurePositionMarker(position);
            if (!cameraCentered) { map.animateCamera(org.maplibre.android.camera.CameraUpdateFactory.newLatLngZoom(position, 15)); cameraCentered = true; }
        }
        if (navigating) updateGuidance(location, false);
    }

    private void ensurePositionMarker(LatLng position) {
        if (map == null) return;
        if (positionMarker == null) {
            positionMarker = map.addMarker(new MarkerOptions().position(position)
                    .icon(positionIcon()).title("Posisi GPS HP"));
        } else {
            positionMarker.setPosition(position);
        }
    }

    /** Blue navigation puck in a white ring, large enough to survive the 240 px snapshot. */
    private Icon positionIcon() {
        if (positionIcon != null) return positionIcon;
        int size = dp(72);
        Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(bitmap);
        Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
        float center = size / 2f;
        paint.setColor(Color.argb(70, 0, 0, 0));
        canvas.drawCircle(center, center + dp(2), dp(17), paint);
        paint.setColor(Color.WHITE);
        canvas.drawCircle(center, center, dp(17), paint);
        paint.setColor(Color.rgb(26, 115, 232));
        Path arrow = new Path();
        arrow.moveTo(center, center - dp(12));
        arrow.lineTo(center + dp(9), center + dp(10));
        arrow.lineTo(center, center + dp(5));
        arrow.lineTo(center - dp(9), center + dp(10));
        arrow.close();
        canvas.drawPath(arrow, paint);
        positionIcon = IconFactory.getInstance(this).fromBitmap(bitmap);
        return positionIcon;
    }

    private void updateGuidance(Location fix, boolean force) {
        if (steps.isEmpty() || activeStep >= steps.size()) return;
        Step step = steps.get(activeStep);
        double crossTrack = step.crossTrackTo(fix);
        long now = System.currentTimeMillis();
        if (crossTrack > 70) offRouteFixes++; else offRouteFixes = 0;
        if (offRouteFixes >= 3 && now - lastRerouteAt > 20_000L) {
            offRouteFixes = 0; lastRerouteAt = now;
            instruction.setText("Keluar dari rute \u2022 menghitung ulang\u2026");
            requestRoute();
        }
        // Remaining distance along the step being driven = distance to the NEXT
        // manoeuvre (the start of steps[activeStep + 1]).
        double distance = step.distanceTo(fix);
        while (distance < 22 && activeStep < steps.size() - 1) {
            activeStep++;
            step = steps.get(activeStep);
            distance = step.distanceTo(fix);
        }
        Step next = activeStep + 1 < steps.size() ? steps.get(activeStep + 1) : null;
        Step afterNext = activeStep + 2 < steps.size() ? steps.get(activeStep + 2) : null;
        boolean arriving = (next != null && next.isArrival && distance < 35)
                || (next == null && step.isArrival && distance < 35);
        if (arriving) {
            instruction.setText("Tiba di tujuan");
            sendNav("NAV=OFF");
            navigating = false;
            mainHandler.removeCallbacks(mapFrameTicker);
            startButton.setText("Pilih tujuan baru");
            return;
        }
        // Banner/payload describe the upcoming manoeuvre, not the one just passed.
        Step guidance = next != null ? next : step;
        String road = guidance.name.isEmpty()
                ? (guidance.isArrival ? "Tujuan" : (step.name.isEmpty() ? "Jalan" : step.name))
                : guidance.name;
        instruction.setText(guidance.instruction + " \u2022 " + distanceLabel(distance) + " \u2022 " + road);
        if (force || now - lastBleAt >= 1000) {
            lastBleAt = now;
            int speed = fix.hasSpeed() ? Math.round(fix.getSpeed() * 3.6f) : -1;
            int heading = fix.hasBearing() && fix.hasSpeed() && fix.getSpeed() > 1 ? Math.round(fix.getBearing()) : -1;
            long eta = estimateRemainingSeconds(distance);
            double remain = estimateRemainingMeters(distance);
            StringBuilder payload = new StringBuilder(String.format(Locale.US,
                    "NAV=ON;LAT=%.6f;LON=%.6f;SPD=%d;HDG=%d;ACC=%d;DIR=%s;MANEUVER=%s;DIST=%dm;ROAD=%s;ETA=%s;REMAIN=%dm;ARRIVE=%s",
                    fix.getLatitude(), fix.getLongitude(), speed, heading,
                    fix.hasAccuracy() ? Math.round(fix.getAccuracy()) : -1,
                    directionKey(guidance), guidance.maneuver,
                    Math.max(0, Math.round(distance)), sanitize(shortenRoad(road), 28),
                    etaLabel(eta), Math.max(0, Math.round(remain)), arrivalClock(eta)));
            // Chip for the manoeuvre after the upcoming one, only when it follows
            // within 1 km (next.distance is the length of the upcoming segment).
            if (afterNext != null && next != null && next.distance > 0 && next.distance <= 1000) {
                payload.append(String.format(Locale.US, ";NEXT=%s;NEXTDIST=%dm",
                        afterNext.maneuver, Math.round(next.distance)));
            }
            sendNav(payload.toString());
        }
        if (map != null && (force || fix.hasBearing())) {
            double bearing = fix.hasBearing() && fix.hasSpeed() && fix.getSpeed() > 1
                    ? fix.getBearing() : map.getCameraPosition().bearing;
            // Top padding puts the puck in the lower third of the square snapshot
            // (about y=158 of 240), leaving the road ahead visible under the banner.
            double topPadding = mapView.getWidth() * 0.32;
            map.animateCamera(org.maplibre.android.camera.CameraUpdateFactory.newCameraPosition(
                    new CameraPosition.Builder()
                            .target(new LatLng(fix.getLatitude(), fix.getLongitude()))
                            .zoom(zoomForSpeed(fix))
                            .bearing(bearing).tilt(35)
                            .padding(0, topPadding, 0, 0)
                            .build()));
        }
    }

    private double zoomForSpeed(Location fix) {
        float kmh = fix.hasSpeed() ? fix.getSpeed() * 3.6f : 0f;
        if (kmh < 10) return 17.5;
        if (kmh < 30) return 17.0;
        if (kmh < 50) return 16.5;
        if (kmh < 80) return 16.0;
        return 15.5;
    }

    private String directionKey(Step guidance) {
        if (guidance.maneuver.contains("UTURN")) return "UTURN";
        if (guidance.maneuver.contains("LEFT")) return "LEFT";
        if (guidance.maneuver.contains("RIGHT")) return "RIGHT";
        return "STRAIGHT";
    }

    private String shortenRoad(String road) {
        if (road.startsWith("Jalan ")) return "Jl. " + road.substring(6);
        return road;
    }

    private long estimateRemainingSeconds(double currentStepDistance) {
        if (steps.isEmpty()) return 0;
        Step active = steps.get(Math.min(activeStep, steps.size() - 1));
        double total = active.distance <= 1 ? 0 : active.duration * Math.min(1, currentStepDistance / active.distance);
        for (int i = activeStep + 1; i < steps.size(); i++) total += steps.get(i).duration;
        return Math.max(0, Math.round(total));
    }

    private double estimateRemainingMeters(double currentStepDistance) {
        double total = Math.max(0, currentStepDistance);
        for (int i = activeStep + 1; i < steps.size(); i++) total += steps.get(i).distance;
        return total;
    }

    private String arrivalClock(long etaSeconds) {
        return new SimpleDateFormat("HH.mm", Locale.US)
                .format(new Date(System.currentTimeMillis() + etaSeconds * 1000L));
    }

    private String distanceLabel(double meters) {
        if (meters >= 1000) return String.format(Locale.getDefault(), "%.1f km", meters / 1000);
        return Math.round(meters / 10.0) * 10 + " m";
    }

    private String etaLabel(long seconds) {
        long minutes = Math.max(0, Math.round(seconds / 60.0));
        return minutes >= 60 ? (minutes / 60) + "j " + (minutes % 60) + "m" : minutes + "m";
    }

    private String sanitize(String value, int max) {
        String clean = value.replace(';', ' ').replace('|', ' ').replace(',', ' ').replace('\n', ' ').trim();
        return clean.substring(0, Math.min(max, clean.length())).trim();
    }

    private void sendNav(String payload) {
        Intent intent = new Intent(this, CockpitBleService.class).setAction(CockpitBleService.ACTION_SEND_NAV).putExtra(CockpitBleService.EXTRA_PAYLOAD, payload);
        try { startService(intent); } catch (RuntimeException ignored) { }
    }

    /** Send only a MapLibre-rendered map tile view, never the phone display or app UI. */
    private void requestMapFrame() {
        if (!navigating || !activityVisible || map == null || mapFrameInProgress || System.currentTimeMillis() - lastMapFrameAt < 2_500L) return;
        mapFrameInProgress = true;
        lastMapFrameAt = System.currentTimeMillis();
        map.snapshot(bitmap -> {
            try {
                if (!activityVisible || !navigating) return;
                if (bitmap == null || bitmap.getWidth() == 0 || bitmap.getHeight() == 0) return;
                int side = Math.min(bitmap.getWidth(), bitmap.getHeight());
                int left = (bitmap.getWidth() - side) / 2, top = (bitmap.getHeight() - side) / 2;
                Bitmap square = Bitmap.createBitmap(240, 240, Bitmap.Config.RGB_565);
                Canvas canvas = new Canvas(square);
                canvas.drawBitmap(bitmap, new Rect(left, top, left + side, top + side), new Rect(0, 0, 240, 240), null);
                Paint attribution = new Paint(Paint.ANTI_ALIAS_FLAG);
                attribution.setTextSize(7f); attribution.setColor(Color.rgb(95, 99, 104));
                attribution.setShadowLayer(1.5f, 0, 0, Color.WHITE);
                attribution.setTextAlign(Paint.Align.RIGHT);
                canvas.drawText("\u00a9 OpenStreetMap", 234, 194, attribution);
                // Prefer a crisp frame, but step quality down instead of dropping
                // the frame entirely when it would exceed the BLE budget.
                byte[] jpeg = null;
                for (int quality : new int[]{72, 58, 44, 32}) {
                    ByteArrayOutputStream output = new ByteArrayOutputStream();
                    square.compress(Bitmap.CompressFormat.JPEG, quality, output);
                    jpeg = output.toByteArray();
                    if (jpeg.length <= 28 * 1024) break;
                }
                square.recycle();
                if (bitmap != square && !bitmap.isRecycled()) bitmap.recycle();
                if (jpeg != null && jpeg.length <= 28 * 1024) {
                    Intent upload = new Intent(this, CockpitBleService.class).setAction(CockpitBleService.ACTION_UPLOAD_MAP_FRAME)
                            .putExtra(CockpitBleService.EXTRA_IMAGE, jpeg);
                    try { startService(upload); } catch (RuntimeException ignored) { }
                }
            } finally { mapFrameInProgress = false; }
        });
    }

    private void stopNavigation() {
        navigating = false; mainHandler.removeCallbacks(mapFrameTicker); steps.clear(); sendNav("NAV=OFF");
        if (map != null && current != null) {
            map.animateCamera(org.maplibre.android.camera.CameraUpdateFactory.newCameraPosition(
                    new CameraPosition.Builder()
                            .target(new LatLng(current.getLatitude(), current.getLongitude()))
                            .zoom(15).bearing(0).tilt(0).padding(0, 0, 0, 0).build()));
        }
        startButton.setText("Pilih tujuan di peta"); instruction.setText("Navigasi dihentikan");
    }

    private void toast(String text) { Toast.makeText(this, text, Toast.LENGTH_SHORT).show(); }
    @Override public void onRequestPermissionsResult(int request, String[] permissions, int[] results) { super.onRequestPermissionsResult(request, permissions, results); if (request == 71 && results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) startLocation(); }
    @Override protected void onStart() { super.onStart(); activityVisible = true; mapView.onStart(); startLocation(); if (navigating) mainHandler.postDelayed(mapFrameTicker, 1200L); }
    @Override protected void onResume() { super.onResume(); mapView.onResume(); }
    @Override protected void onPause() { mapView.onPause(); super.onPause(); }
    @Override protected void onStop() { activityVisible = false; mainHandler.removeCallbacks(mapFrameTicker); if (locations != null) locations.removeUpdates(this); mapView.onStop(); super.onStop(); }
    @Override protected void onDestroy() { mainHandler.removeCallbacksAndMessages(null); mapView.onDestroy(); worker.shutdownNow(); super.onDestroy(); }
    @Override public void onLowMemory() { super.onLowMemory(); mapView.onLowMemory(); }
    @Override protected void onSaveInstanceState(Bundle state) { super.onSaveInstanceState(state); mapView.onSaveInstanceState(state); }
    @Override public void onStatusChanged(String provider, int status, Bundle extras) { }
    @Override public void onProviderEnabled(String provider) { }
    @Override public void onProviderDisabled(String provider) { }

    private static final class Step {
        String instruction, name, direction, maneuver;
        double distance, duration, lat, lon;
        final ArrayList<LatLng> geometry = new ArrayList<>();
        boolean isArrival;
        static Step parse(JSONObject json) throws Exception {
            Step s = new Step(); s.distance = json.optDouble("distance"); s.duration = json.optDouble("duration"); s.name = json.optString("name", "");
            JSONObject m = json.getJSONObject("maneuver"); s.lat = m.getJSONArray("location").getDouble(1); s.lon = m.getJSONArray("location").getDouble(0);
            JSONArray coordinates = json.getJSONObject("geometry").getJSONArray("coordinates");
            for (int i = 0; i < coordinates.length(); i++) { JSONArray c = coordinates.getJSONArray(i); s.geometry.add(new LatLng(c.getDouble(1), c.getDouble(0))); }
            String type = m.optString("type", "continue"), modifier = m.optString("modifier", "straight"); s.isArrival = "arrive".equals(type);
            String side = modifier.toUpperCase(Locale.ROOT);
            s.direction = side;
            if (type.equals("roundabout") || type.equals("rotary")) s.maneuver = "ROUNDABOUT";
            else if (type.equals("arrive")) s.maneuver = "ARRIVE";
            else if (type.equals("depart")) s.maneuver = "STRAIGHT";
            else if (type.equals("merge")) s.maneuver = "MERGE";
            else if (type.equals("on_ramp") || type.equals("off_ramp")) s.maneuver = "RAMP_" + (modifier.contains("right") ? "RIGHT" : "LEFT");
            else if (type.equals("fork")) s.maneuver = "KEEP_" + (modifier.contains("right") ? "RIGHT" : "LEFT");
            else if (type.equals("turn") || type.equals("end_of_road")) {
                if (modifier.contains("uturn")) s.maneuver = "UTURN";
                else if (modifier.contains("slight")) s.maneuver = "SLIGHT_" + (modifier.contains("right") ? "RIGHT" : "LEFT");
                else if (modifier.contains("sharp")) s.maneuver = "SHARP_" + (modifier.contains("right") ? "RIGHT" : "LEFT");
                else s.maneuver = "TURN_" + (modifier.contains("right") ? "RIGHT" : "LEFT");
            } else s.maneuver = "STRAIGHT";
            s.instruction = s.isArrival ? "Tiba" : "Lanjut";
            if (type.equals("turn") || type.equals("end_of_road")) s.instruction = "Belok " + sideToIndonesian(modifier);
            if (type.equals("roundabout") || type.equals("rotary")) s.instruction = "Masuk bundaran";
            if (type.equals("merge")) s.instruction = "Gabung ke jalan";
            if (type.equals("fork")) s.instruction = "Ambil cabang " + sideToIndonesian(modifier);
            if (type.equals("on_ramp")) s.instruction = "Masuk ramp " + sideToIndonesian(modifier);
            if (type.equals("off_ramp")) s.instruction = "Keluar ramp " + sideToIndonesian(modifier);
            if (type.equals("depart")) s.instruction = "Mulai perjalanan";
            return s;
        }
        private static String sideToIndonesian(String modifier) {
            return modifier.contains("left") ? "kiri" : modifier.contains("right") ? "kanan" : "lurus";
        }
        double distanceTo(Location from) {
            if (geometry.size() < 2) { float[] out = new float[1]; Location.distanceBetween(from.getLatitude(), from.getLongitude(), lat, lon, out); return out[0]; }
            double bestCrossTrack = Double.MAX_VALUE, remaining = 0;
            for (int i = 0; i < geometry.size() - 1; i++) {
                LatLng a = geometry.get(i), b = geometry.get(i + 1);
                double cos = Math.cos(Math.toRadians(from.getLatitude()));
                double ax = Math.toRadians(a.getLongitude() - from.getLongitude()) * 6371000.0 * cos;
                double ay = Math.toRadians(a.getLatitude() - from.getLatitude()) * 6371000.0;
                double bx = Math.toRadians(b.getLongitude() - from.getLongitude()) * 6371000.0 * cos;
                double by = Math.toRadians(b.getLatitude() - from.getLatitude()) * 6371000.0;
                double dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
                double t = length2 == 0 ? 0 : Math.max(0, Math.min(1, -(ax * dx + ay * dy) / length2));
                double px = ax + t * dx, py = ay + t * dy, cross = Math.hypot(px, py);
                if (cross < bestCrossTrack) {
                    bestCrossTrack = cross;
                    float[] segment = new float[1]; Location.distanceBetween(a.getLatitude(), a.getLongitude(), b.getLatitude(), b.getLongitude(), segment);
                    double left = segment[0] * (1 - t);
                    for (int j = i + 1; j < geometry.size() - 1; j++) {
                        LatLng p = geometry.get(j), q = geometry.get(j + 1); float[] d = new float[1];
                        Location.distanceBetween(p.getLatitude(), p.getLongitude(), q.getLatitude(), q.getLongitude(), d); left += d[0];
                    }
                    remaining = left;
                }
            }
            return bestCrossTrack > 120 ? remaining + bestCrossTrack : remaining;
        }
        double crossTrackTo(Location from) {
            if (geometry.size() < 2) { float[] out = new float[1]; Location.distanceBetween(from.getLatitude(), from.getLongitude(), lat, lon, out); return out[0]; }
            double best = Double.MAX_VALUE, cos = Math.cos(Math.toRadians(from.getLatitude()));
            for (int i = 0; i < geometry.size() - 1; i++) {
                LatLng a = geometry.get(i), b = geometry.get(i + 1);
                double ax = Math.toRadians(a.getLongitude() - from.getLongitude()) * 6371000.0 * cos;
                double ay = Math.toRadians(a.getLatitude() - from.getLatitude()) * 6371000.0;
                double bx = Math.toRadians(b.getLongitude() - from.getLongitude()) * 6371000.0 * cos;
                double by = Math.toRadians(b.getLatitude() - from.getLatitude()) * 6371000.0;
                double dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy;
                double t = len == 0 ? 0 : Math.max(0, Math.min(1, -(ax * dx + ay * dy) / len));
                best = Math.min(best, Math.hypot(ax + t * dx, ay + t * dy));
            }
            return best;
        }
    }

}
