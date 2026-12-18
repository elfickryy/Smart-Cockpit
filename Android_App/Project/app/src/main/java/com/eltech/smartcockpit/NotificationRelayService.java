package com.eltech.smartcockpit;

import android.app.Notification;
import android.service.notification.NotificationListenerService;
import android.service.notification.StatusBarNotification;
import android.os.Bundle;

public class NotificationRelayService extends NotificationListenerService {
    private static final String WHATSAPP = "com.whatsapp";
    private static final String WHATSAPP_BUSINESS = "com.whatsapp.w4b";

    @Override public void onNotificationPosted(StatusBarNotification sbn) {
        if (sbn == null || sbn.getNotification() == null) return;
        String packageName = sbn.getPackageName();
        Bundle extras = sbn.getNotification().extras;
        if (extras == null) return;

        String title = charSequence(extras.getCharSequence(Notification.EXTRA_TITLE));
        String body = charSequence(extras.getCharSequence(Notification.EXTRA_BIG_TEXT));
        if (body.isEmpty()) body = charSequence(extras.getCharSequence(Notification.EXTRA_TEXT));
        if (body.isEmpty()) body = charSequence(extras.getCharSequence(Notification.EXTRA_SUB_TEXT));

        if (WHATSAPP.equals(packageName) || WHATSAPP_BUSINESS.equals(packageName)) {
            String message = body.isEmpty() ? title : body;
            if (!message.isEmpty()) {
                String sender = title.isEmpty() ? "WhatsApp" : title;
                send(CockpitBleService.ACTION_SEND_STATUS, "WA=" + clean(sender, 28) + "|" + clean(message, 115));
            }
        }
    }

    private void send(String action, String payload) {
        android.content.Intent intent = new android.content.Intent(this, CockpitBleService.class)
                .setAction(action)
                .putExtra(CockpitBleService.EXTRA_PAYLOAD, payload);
        try {
            startService(intent);
        } catch (IllegalStateException ignored) {
            // Notification text is never persisted; it is forwarded only while the BLE service is active.
        }
    }

    private static String charSequence(CharSequence value) {
        return value == null ? "" : value.toString().trim();
    }

    private static String clean(String value, int maxLength) {
        if (value == null) return "";
        String clean = value.replace(';', ',').replace('|', '/').replace('\n', ' ').replace('\r', ' ').trim();
        if (clean.length() > maxLength) clean = clean.substring(0, maxLength);
        return clean;
    }
}
