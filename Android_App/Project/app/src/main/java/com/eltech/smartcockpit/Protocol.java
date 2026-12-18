package com.eltech.smartcockpit;

import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.UUID;

final class Protocol {
    static final UUID SERVICE = UUID.fromString("9f4c0001-6b7d-4a2e-9c10-1234567890ab");
    static final UUID STATUS = UUID.fromString("9f4c0002-6b7d-4a2e-9c10-1234567890ab");
    static final UUID NAVIGATION = UUID.fromString("9f4c0003-6b7d-4a2e-9c10-1234567890ab");
    static final UUID WALLPAPER_TRANSFER = UUID.fromString("9f4c0004-6b7d-4a2e-9c10-1234567890ab");
    static final int WALLPAPER_MAX_BYTES = 128 * 1024;
    static final byte WALLPAPER_START = 0x01;
    static final byte WALLPAPER_DATA = 0x02;
    static final byte WALLPAPER_END = 0x03;
    static final byte MAP_FRAME_START = 0x11;
    static final byte MAP_FRAME_DATA = 0x12;
    static final byte MAP_FRAME_END = 0x13;

    private Protocol() {}

    static byte[] encode(String value) {
        return value.getBytes(StandardCharsets.UTF_8);
    }

    static String timeNow() {
        return new java.text.SimpleDateFormat("HH:mm:ss", Locale.US).format(new java.util.Date());
    }
}
