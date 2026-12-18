package com.eltech.smartcockpit;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;

import java.util.Locale;

/** Values Android actually exposes from the phone battery sensor. */
final class PhoneTelemetry {
    private PhoneTelemetry() { }

    static float batteryTemperatureC(Context context) {
        Intent battery = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (battery == null || !battery.hasExtra(BatteryManager.EXTRA_TEMPERATURE)) return Float.NaN;
        float temperature = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Integer.MIN_VALUE) / 10.0f;
        return temperature >= -20.0f && temperature <= 70.0f ? temperature : Float.NaN;
    }

    static String temperatureField(Context context) {
        float temperature = batteryTemperatureC(context);
        return Float.isNaN(temperature) ? "" : ";TEMP=" + String.format(Locale.US, "%.1f", temperature);
    }
}
