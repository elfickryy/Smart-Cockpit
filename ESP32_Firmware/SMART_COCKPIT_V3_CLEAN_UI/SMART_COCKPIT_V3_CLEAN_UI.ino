#define LGFX_USE_V1

#include <Arduino.h>
#include <SPI.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <LittleFS.h>  // Must precede LovyanGFX: enables LittleFS image support.
#include <LovyanGFX.hpp>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include "bg_assets.h"

// SMART COCKPIT V4 UI - ESP32-C3 Super Mini + GC9A01 round 240x240
// V2 BLE UUIDs are retained. New phone payloads:
// STATUS: BAT=85;TIME=09:41:20;TEMP=31.5;WA=EL Tech|Piye bolo, mening poraa, josjis to?
// NAV:    NAV=ON;LAT=..;LON=..;SPD=..;HDG=..;DIR=LEFT;MANEUVER=TURN_LEFT;
//         DIST=250m;ROAD=Jl. Merdeka;ETA=12m;REMAIN=4200m;ARRIVE=20.11;
//         NEXT=TURN_RIGHT;NEXTDIST=800m   (manoeuvre fields describe the
//         upcoming turn; NEXT is the one after it, when within 1 km)

#define TFT_MOSI 6
#define TFT_SCLK 4
#define TFT_CS   7
#define TFT_DC   2
#define TFT_RST  1
#define TEMP_MIN -20.0f
#define TEMP_MAX 70.0f
#define WHATSAPP_DURATION_MIN 6000UL
#define WHATSAPP_DURATION_MAX 15000UL
#define WALLPAPER_MAX_BYTES (128UL * 1024UL)

#define C_BLACK   0x0000
#define C_NAVY    0x0843
#define C_PANEL   0x18C7
#define C_CYAN    0x07FF
#define C_BLUE    0x039F
#define C_PURPLE  0x781F
#define C_YELLOW  0xFFE0
#define C_PINK    0xFBB7
#define C_ORANGE  0xFD20
#define C_RED     0xF800
#define C_GREEN   0x07E0
#define C_WHITE   0xFFFF
#define C_GREY    0x9CF3
#define C_MUTED   0x632C

#define BLE_DEVICE_NAME "SMART COCKPIT"
#define SERVICE_UUID "9f4c0001-6b7d-4a2e-9c10-1234567890ab"
#define STATUS_UUID  "9f4c0002-6b7d-4a2e-9c10-1234567890ab"
#define NAV_UUID     "9f4c0003-6b7d-4a2e-9c10-1234567890ab"
#define WALLPAPER_TRANSFER_UUID "9f4c0004-6b7d-4a2e-9c10-1234567890ab"

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_GC9A01 panel; lgfx::Bus_SPI bus;
public:
  LGFX() {
    // 20 MHz is stable on the short, unshielded wires normally used with GC9A01.
    // 40 MHz produces random pixels/noise on many ESP32-C3 installations.
    auto b = bus.config(); b.spi_host = SPI2_HOST; b.spi_mode = 0; b.freq_write = 20000000;
    b.freq_read = 8000000; b.spi_3wire = true; b.use_lock = true; b.dma_channel = SPI_DMA_CH_AUTO;
    b.pin_sclk = TFT_SCLK; b.pin_mosi = TFT_MOSI; b.pin_miso = -1; b.pin_dc = TFT_DC;
    bus.config(b); panel.setBus(&bus);
    auto p = panel.config(); p.pin_cs = TFT_CS; p.pin_rst = TFT_RST; p.pin_busy = -1;
    p.panel_width = 240; p.panel_height = 240; p.memory_width = 240; p.memory_height = 240;
    p.offset_x = 0; p.offset_y = 0; p.offset_rotation = 0; p.readable = false; p.invert = true; p.rgb_order = false;
    panel.config(p); setPanel(&panel);
  }
};

LGFX tft;
LGFX_Sprite dashboardSprite(&tft);
LGFX_Sprite pacmanPatchSprite(&tft);
volatile bool bleConnected = false, bluetoothDirty = false, newStatusReceived = false, newNavigationReceived = false;
portMUX_TYPE bleMux = portMUX_INITIALIZER_UNLOCKED;
char pendingStatus[160] = "", pendingNavigation[260] = "";
bool phoneTimeValid = false, mapsActive = false;
int phoneHour = 0, phoneMinute = 0, phoneSecond = 0, phoneBattery = -1;
unsigned long lastPhoneTimeMillis = 0, whatsappUntil = 0;
float phoneTemperature = -1000.0f;
char navigationText[96] = "READY";
char mapDirection[20] = "", mapDistance[24] = "", mapRoad[64] = "";
char mapManeuver[20] = "", mapEta[24] = "";
char mapArrive[8] = "", mapNextManeuver[20] = "";
int mapRemainMeters = -1, mapNextDistMeters = -1;
int mapDistMeters = -1;
float mapDistRawM = 0.0f;
// --- Live navigation state fed from the phone (real GPS + compass) ---
bool navLive = false;
double navLat = 0.0, navLon = 0.0;
float navSpeedKmh = -1.0f;   // phone's real speed (km/h), -1 = unknown
float navHeading = -1.0f;    // phone's real compass/heading (deg), -1 = unknown
float navAccuracy = -1.0f;
unsigned long lastNavFixMillis = 0;
bool mapRedrawPending = false;
float navHeadingForRedraw = -1.0f;
bool mapArrowVisible = true;
unsigned long lastMapArrowBlink = 0;
char whatsappSender[42] = "WhatsApp", whatsappMessage[100] = "";
bool littlefsAvailable = false, wallpaperAvailable = false, mapFrameAvailable = false, wallpaperRefreshRequested = false, nailongAvailable = false, idleNailongActive = false;
unsigned long idleVisualStarted = 0, lastNailongFrame = 0;
uint8_t nailongFrame = 0;
uint8_t lightningFrame = 0, lightningLastFrame = 0;
bool lightningActive = false;
unsigned long lightningStartedAt = 0, nextLightningAt = 0;
// Half-ring Pacman animation (upper arc only, so it never touches the floor).
int16_t pacmanAngle = -90;      // start at the top of the dial
int8_t pacmanDir = 1;           // +1 = clockwise, -1 = counter-clockwise
unsigned long lastPacmanStep = 0;
const int16_t PACMAN_SWEEP = 178;  // degrees covered: a bit more than half a circle
bool dashboardSpriteReady = false, pacmanPatchReady = false;
char lastRenderedClock[6] = "";
// The 20 source frames are stored at 144 px square.  This keeps all frames
// inside the existing LittleFS partition while providing a substantially
// smoother idle animation than three full-screen stills.
const uint16_t NAILONG_FRAME_WIDTH = 144;
const uint16_t NAILONG_FRAME_HEIGHT = 144;
const uint16_t NAILONG_FRAME_X = (240 - NAILONG_FRAME_WIDTH) / 2;
const uint16_t NAILONG_FRAME_Y = (240 - NAILONG_FRAME_HEIGHT) / 2;
const size_t NAILONG_FRAME_BYTES = (size_t)NAILONG_FRAME_WIDTH * NAILONG_FRAME_HEIGHT * 2UL;
const uint8_t NAILONG_FRAME_COUNT = 20;
uint16_t nailongPixelBuffer[NAILONG_FRAME_WIDTH * 12];

#include "ble_wallpaper_upload.h"

enum ScreenMode { DASHBOARD, WHATSAPP, MAPS, WALLPAPER, IDLE_ANIMATION };
ScreenMode screenMode = DASHBOARD;

void roundFrame(uint16_t accent) {
  // The panel is physically round already. A drawn circular border only
  // crowds the layout and makes content near the edge look cut off.
  (void)accent;
  tft.fillScreen(C_NAVY);
}

void printCenter(const char* text, int y, uint16_t color, uint8_t size) {
  // Transparent text: do not paint a dark rectangle over the coloured panels.
  tft.setTextDatum(MC_DATUM); tft.setTextColor(color); tft.setTextSize(size); tft.drawString(text, 120, y);
}

template <typename GFX>
void printCenterOn(GFX& gfx, const char* text, int y, uint16_t color, uint8_t size) {
  gfx.setTextDatum(MC_DATUM); gfx.setTextColor(color); gfx.setTextSize(size); gfx.drawString(text, 120, y);
}

void getClock(char* out, size_t len) {
  unsigned long total;
  if (phoneTimeValid) total = phoneHour * 3600UL + phoneMinute * 60UL + phoneSecond + (millis() - lastPhoneTimeMillis) / 1000UL;
  else total = millis() / 1000UL;
  total %= 86400UL;
  snprintf(out, len, "%02lu:%02lu", total / 3600UL, (total / 60UL) % 60UL);
}



void drawBluetooth(int x, int y) {
  uint16_t c = bleConnected ? C_CYAN : C_MUTED;
  tft.drawLine(x, y - 8, x, y + 8, c); tft.drawLine(x, y - 8, x + 6, y - 2, c); tft.drawLine(x + 6, y - 2, x - 5, y + 8, c);
  tft.drawLine(x - 5, y - 8, x + 6, y - 2, c); tft.drawLine(x + 6, y - 2, x - 5, y + 8, c);
}

// Lightweight Nailong-inspired mascot, drawn with primitives so no bitmap,
// SD card, or extra RAM is needed on the ESP32-C3.
void drawNailong(int cx, int cy, int bob) {
  int y = cy + bob;
  tft.fillCircle(cx, y + 26, 38, C_YELLOW);                 // body
  tft.fillCircle(cx, y - 10, 35, C_YELLOW);                 // head
  tft.fillTriangle(cx - 27, y - 35, cx - 14, y - 57, cx - 4, y - 34, C_ORANGE);
  tft.fillTriangle(cx + 5, y - 34, cx + 16, y - 57, cx + 28, y - 34, C_ORANGE);
  tft.fillCircle(cx, y + 31, 22, C_WHITE);                  // belly
  tft.fillCircle(cx - 13, y - 12, 4, C_BLACK);              // eyes
  tft.fillCircle(cx + 13, y - 12, 4, C_BLACK);
  tft.fillCircle(cx - 14, y - 14, 1, C_WHITE);
  tft.fillCircle(cx + 12, y - 14, 1, C_WHITE);
  tft.fillCircle(cx - 28, y + 1, 7, C_PINK);                // cheeks
  tft.fillCircle(cx + 28, y + 1, 7, C_PINK);
  tft.drawLine(cx - 6, y + 4, cx, y + 8, C_BLACK);          // smile
  tft.drawLine(cx, y + 8, cx + 6, y + 4, C_BLACK);
  tft.fillTriangle(cx - 35, y + 29, cx - 54, y + 15, cx - 42, y + 42, C_YELLOW);
  tft.fillTriangle(cx + 35, y + 29, cx + 54, y + 15, cx + 42, y + 42, C_YELLOW);
}

const float BOOT_PI = 3.14159265f;
const int BOOT_DOT_COUNT = 24;
// 1.28-inch GC9A01 is a 240 px circle (radius 120). 102 px keeps Pacman's
// 12 px body inside the visible round glass while leaving the brand untouched.
const int BOOT_RING_RADIUS = 102;
const uint16_t bootDotColors[] = { C_PINK, C_CYAN, C_YELLOW, C_PURPLE, C_GREEN, C_ORANGE };

void drawBootDot(int index) {
  float angle = -BOOT_PI / 2.0f + (2.0f * BOOT_PI * index / BOOT_DOT_COUNT);
  int x = 120 + (int)(cosf(angle) * BOOT_RING_RADIUS);
  int y = 120 + (int)(sinf(angle) * BOOT_RING_RADIUS);
  tft.fillCircle(x, y, 3, bootDotColors[index % 6]);
}

void drawBootPacman(float angle, bool mouthOpen) {
  float travel = angle + BOOT_PI / 2.0f;
  float dx = cosf(travel), dy = sinf(travel);
  float px = -dy, py = dx;
  int x = 120 + (int)(cosf(angle) * BOOT_RING_RADIUS);
  int y = 120 + (int)(sinf(angle) * BOOT_RING_RADIUS);
  tft.fillCircle(x, y, 12, C_YELLOW);
  int mouth = mouthOpen ? 9 : 4;
  tft.fillTriangle(x, y,
                   x + (int)(dx * 14 + px * mouth), y + (int)(dy * 14 + py * mouth),
                   x + (int)(dx * 14 - px * mouth), y + (int)(dy * 14 - py * mouth), C_NAVY);
  tft.fillCircle(x + (int)(-dy * 5 - dx * 3), y + (int)(dx * 5 - dy * 3), 2, C_BLACK);
}

void playBootAnimation() {
  // Draw the scene once. Subsequent frames touch only Pacman's 30x30 area,
  // preventing the full-screen tearing that this round TFT shows on redraws.
  roundFrame(C_CYAN);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_PINK); tft.setTextSize(3); tft.drawString("SMART", 120, 91);
  tft.setTextColor(C_CYAN); tft.drawString("COCKPIT", 120, 119);
  tft.setTextColor(C_PURPLE); tft.setTextSize(2); tft.drawString("by: EL Tech", 120, 146);
  for (int i = 0; i < BOOT_DOT_COUNT; i++) drawBootDot(i);

  float previousAngle = -BOOT_PI / 2.0f;
  for (int frame = 0; frame < 36; frame++) {
    float angle = -BOOT_PI / 2.0f + (2.0f * BOOT_PI * frame / 36.0f);
    if (frame) {
      int oldX = 120 + (int)(cosf(previousAngle) * BOOT_RING_RADIUS);
      int oldY = 120 + (int)(sinf(previousAngle) * BOOT_RING_RADIUS);
      tft.fillRect(oldX - 14, oldY - 14, 29, 29, C_NAVY);
    }
    drawBootPacman(angle, (frame & 1) == 0);
    previousAngle = angle;
    delay(45);
  }
}

uint16_t rgb565(uint8_t red, uint8_t green, uint8_t blue) {
  return ((uint16_t)(red & 0xF8) << 8) | ((uint16_t)(green & 0xFC) << 3) | (blue >> 3);
}

template <typename GFX>
void drawDashboardBackground(GFX& gfx) {
  // Raw RGB565 copy of the artwork, embedded in flash. No JPEG decoder,
  // no LittleFS: the background always shows.
  gfx.pushImage(0, 0, 240, 240, (const lgfx::rgb565_t*)BG_RGB565_240);
}

// ---------------------------------------------------------------------------
// Half-ring RGB Pacman
// ---------------------------------------------------------------------------
// The arc hugs the outer edge of the glass and covers only the area between the
// title and the clock. Pacman runs along it, eating the colour dots, and
// reverses at both ends - clockwise first.
//
// Geometry, measured from the centre (120,120). On a 240 px round screen the
// three wishes (hug the rim, reach the clock, cover half a circle) cannot all
// hold at once, so this is the widest arc that still fits the glass:
//   radius 102 + body 8 = 110 px -> 10 px inside the 120 px rim
//   end point y = 120 +/- 102*sin(18) -> 88 and 152, i.e. the arc sweeps from
//   well above the Suhu/HP labels right down to just above the clock band (172)
//   horizontal reach at the ends: x = 120 +/- 97, the widest the glass allows
const int16_t PACMAN_RADIUS = 102;
const int16_t PACMAN_DOT_RADIUS = 3;
const int16_t PACMAN_BODY = 8;
const float PACMAN_PI = 3.14159265f;
// Sweep runs from 8 o'clock, over the top, down to 4 o'clock. Clock positions
// map to degrees from 12 o'clock: 8 o'clock = -120, 4 o'clock = +120.
// At r=102 that puts the ends at y = 120 + 102*sin(30) = 171, exactly on the
// top edge of the clock band, and x = 120 +/- 88, still inside the glass.
const int16_t PACMAN_LIMIT = 120;
// Mouth colour matches the artwork's empty navy so the wedge looks cut out.
#define PACMAN_MOUTH_COLOR 0x0843
bool PACMAN_MOUTH_OPEN = true;

inline uint16_t hue565(uint8_t hue) {
  // 0..255 wheel mapped to RGB565, same style as the old colourWheel().
  const uint8_t region = hue / 43;
  const uint8_t step = (hue - region * 43) * 6;
  uint8_t r = 0, g = 0, b = 0;
  switch (region) {
    case 0: r = 255; g = step; b = 0; break;
    case 1: r = 255 - step; g = 255; b = 0; break;
    case 2: r = 0; g = 255; b = step; break;
    case 3: r = 0; g = 255 - step; b = 255; break;
    case 4: r = step; g = 0; b = 255; break;
    default: r = 255; g = 0; b = 255 - step; break;
  }
  return ((uint16_t)(r & 0xF8) << 8) | ((uint16_t)(g & 0xFC) << 3) | (b >> 3);
}

// Unnormalised angle -> on screen point, 0 deg = 12 o'clock, clockwise.
inline int halfRingX(float deg) { return 120 + (int)(sinf(deg * PACMAN_PI / 180.0f) * PACMAN_RADIUS); }
inline int halfRingY(float deg) { return 120 - (int)(cosf(deg * PACMAN_PI / 180.0f) * PACMAN_RADIUS); }

// True when Pacman (the "eaten" head) sits on this dot: the dots behind it are
// hidden so the mouth appears to swallow them.
// Draws the dots first, then Pacman on top. The dots use a fixed grid so they
// stay put while only the colours shift; the mouth simply covers the ones it
// has reached, which reads as "eating" without needing per-dot state.
// A gap is left around the top of the arc: the title lives there, and no dot or
// Pacman is allowed to run across the words "SMART COCKPIT".
// Title exclusion box, in screen pixels. Nothing of the Pacman ring is drawn
// inside this rectangle, so the words are never covered. It matches the glyph
// bounds used by drawDashboardWidgets() exactly instead of guessing an angle.
const int16_t TITLE_BOX_X0 = 58, TITLE_BOX_X1 = 182;
const int16_t TITLE_BOX_Y0 = 10, TITLE_BOX_Y1 = 56;

inline bool inTitleBox(int x, int y, int radius) {
  return x + radius >= TITLE_BOX_X0 && x - radius <= TITLE_BOX_X1 &&
         y + radius >= TITLE_BOX_Y0 && y - radius <= TITLE_BOX_Y1;
}

const int16_t DOT_STEP = 8;  // degrees between dots

// Per-dot "already eaten" latch, exactly like the boot animation removes a dot
// after Pacman has passed it. Cleared when Pacman turns around at an end.
bool dotEaten[256];
int16_t dotIndexOf(int16_t deg) { return (int16_t)((deg + PACMAN_LIMIT) / DOT_STEP); }

// First dot angle, walking in `dir`, that is clear of the title box.
int16_t firstFreeDot(int16_t from, int8_t dir) {
  int16_t deg = from;
  for (int16_t i = 0; i < 40; ++i) {
    if (deg < -PACMAN_LIMIT) deg = -PACMAN_LIMIT;
    if (deg > PACMAN_LIMIT) deg = PACMAN_LIMIT;
    if (!inTitleBox(halfRingX((float)deg), halfRingY((float)deg), PACMAN_DOT_RADIUS)) return deg;
    deg += dir * DOT_STEP;
  }
  return from;
}

// Pacman is drawn the same way as on the boot screen: a filled yellow circle
// with a wedge cut out of it toward the direction of travel, plus an eye. The
// mouth therefore looks properly "chaplok" instead of like a painted slit.
// Dots behind the head are gone (dotEaten), so it visibly swallows them.
template <typename GFX>
void drawPacmanRing(GFX& gfx) {
  for (int16_t deg = -PACMAN_LIMIT; deg <= PACMAN_LIMIT; deg += DOT_STEP) {
    const int index = dotIndexOf(deg);
    const int dx = halfRingX((float)deg), dy = halfRingY((float)deg);
    if (inTitleBox(dx, dy, PACMAN_DOT_RADIUS)) continue;  // the hole under the title
    if (dotEaten[index & 0xFF]) continue;                  // already swallowed
    const uint8_t hue = (uint8_t)((deg + PACMAN_LIMIT) * 2);
    gfx.fillCircle(dx, dy, PACMAN_DOT_RADIUS, hue565(hue));
  }

  // Geometry follows drawBootPacman(): travel vector along the arc tangent, its
  // perpendicular spreads the mouth open.
  const float travel = pacmanAngle * PACMAN_PI / 180.0f + pacmanDir * PACMAN_PI / 2.0f;
  const float dx = cosf(travel), dy = sinf(travel);   // forward
  const float px2 = -dy, py2 = dx;                    // perpendicular
  const int px = halfRingX((float)pacmanAngle);
  const int py = halfRingY((float)pacmanAngle);

  gfx.fillCircle(px, py, PACMAN_BODY, C_YELLOW);
  const int mouth = PACMAN_MOUTH_OPEN ? 8 : 4;        // opens and closes
  gfx.fillTriangle(px, py,
                   px + (int)(dx * (PACMAN_BODY + 3) + px2 * mouth), py + (int)(dy * (PACMAN_BODY + 3) + py2 * mouth),
                   px + (int)(dx * (PACMAN_BODY + 3) - px2 * mouth), py + (int)(dy * (PACMAN_BODY + 3) - py2 * mouth),
                   PACMAN_MOUTH_COLOR);
  // eye, offset to the trailing side like the boot animation
  gfx.fillCircle(px + (int)(-dy * 4 - dx * 3), py + (int)(dx * 4 - dy * 3), 2, C_BLACK);
}

// Advance the animation. Returns true when the frame must be redrawn.
bool stepPacmanRing(unsigned long now) {
  bool changed = false;
  if (now - lastPacmanStep >= 40UL) {   // ~25 fps; only the small Pacman area is sent
    lastPacmanStep = now;
    pacmanAngle += pacmanDir * 4;
    // Eat everything the head has already passed.
    for (int16_t deg = -PACMAN_LIMIT; deg <= PACMAN_LIMIT; deg += DOT_STEP) {
      const int16_t behind = (pacmanAngle - deg) * pacmanDir;
      if (behind >= 0 && behind <= 10) dotEaten[dotIndexOf(deg) & 0xFF] = true;
    }
    // Teleport across the title hole: land on the first dot on the far side and
    // swallow it immediately (the "caplok" across the gap).
    if (inTitleBox(halfRingX((float)pacmanAngle), halfRingY((float)pacmanAngle), PACMAN_BODY)) {
      pacmanAngle = firstFreeDot(pacmanAngle + pacmanDir * DOT_STEP, pacmanDir);
      dotEaten[dotIndexOf(pacmanAngle) & 0xFF] = true;
    }
    PACMAN_MOUTH_OPEN = !PACMAN_MOUTH_OPEN;
    // Turning around refills the arc, so there is always something to eat.
    if (pacmanAngle >= PACMAN_LIMIT) {
      pacmanAngle = PACMAN_LIMIT; pacmanDir = -1;
      memset(dotEaten, 0, sizeof(dotEaten));
    } else if (pacmanAngle <= -PACMAN_LIMIT) {
      pacmanAngle = -PACMAN_LIMIT; pacmanDir = 1;
      memset(dotEaten, 0, sizeof(dotEaten));
    }
    changed = true;
  }
  return changed;
}

// Flash the branches painted in background.jpg, using the generated 1bpp mask.
// The calm artwork remains untouched; each strike lights only the branched bolt
// pixels, so the existing Pacman arc remains independent and visible.
template <typename GFX>
void drawLightningStrike(GFX& gfx, uint8_t phase) {
  drawDashboardBackground(gfx);
  uint16_t glow = C_CYAN, core = C_WHITE;
  switch (phase) {
    case 1: glow = C_BLUE; core = C_CYAN; break;
    case 2: glow = C_CYAN; core = C_WHITE; break;
    case 3: glow = 0x03BF; core = C_CYAN; break;
    case 4: glow = C_CYAN; core = C_WHITE; break;
    case 5: glow = C_BLUE; core = 0x5DFF; break;
    default: return;
  }
  for (int y = 0; y < 240; ++y) {
    for (int x = 0; x < 240; ++x) {
      const uint16_t index = y * 240 + x;
      const uint8_t mask = pgm_read_byte(&BG_BOLT_MASK[index >> 3]);
      if (!(mask & (0x80 >> (index & 7)))) continue;
      const uint16_t source = pgm_read_word(&BG_RGB565_240[index]);
      const uint8_t r = (source >> 11) & 0x1F;
      const uint8_t g = (source >> 5) & 0x3F;
      const uint8_t b = source & 0x1F;
      const bool brightCore = (r + 3 < g && r + 3 < b && g > 18 && b > 12);
      gfx.drawPixel(x, y, brightCore ? core : glow);
    }
  }
}



// Draw text over the artwork with a 1 px dark outline. The artwork is very
// busy (lightning, rainbow arc, floor grid), so plain white text disappeared
// against the bright parts. Widening a glyph by 1 px keeps it readable on any
// background without hiding the artwork behind opaque boxes.
template <typename GFX>
void outlinedString(GFX& gfx, const char* text, int x, int y, uint16_t fg, uint16_t outline, uint8_t outlineWidth = 1) {
  gfx.setTextDatum(MC_DATUM);
  gfx.setTextColor(outline);
  for (int dx = -(int)outlineWidth; dx <= outlineWidth; ++dx) {
    for (int dy = -(int)outlineWidth; dy <= outlineWidth; ++dy) {
      if (dx || dy) gfx.drawString(text, x + dx, y + dy);
    }
  }
  gfx.setTextColor(fg);
  gfx.drawString(text, x, y);
}

// Round 240 px layout. With the rainbow arcs painted out of the artwork the
// whole middle is calm, so the readouts can use the full height instead of
// dodging bright paint: title on top, suhu left, HP right, clock at the bottom.
// Every glyph gets a 1 px black outline so it survives a lightning strike.
template <typename GFX>
void drawDashboardWidgets(GFX& gfx) {
  // Title — top centre.
  gfx.setFont(&fonts::FreeSansBold9pt7b);
  outlinedString(gfx, "SMART", 120, 20, C_WHITE, C_BLACK);
  gfx.setFont(&fonts::FreeSansBold12pt7b);
  outlinedString(gfx, "COCKPIT", 120, 42, C_RED, C_WHITE, 2);

  const bool tempValid = phoneTemperature >= TEMP_MIN && phoneTemperature <= TEMP_MAX;
  char tempText[12];
  if (tempValid) snprintf(tempText, sizeof(tempText), "%.1fC", phoneTemperature);
  else strcpy(tempText, "--.-C");

  // Left readout: phone temperature from the BLE link, centred on the dial's middle.
  gfx.setFont(&fonts::Font2); gfx.setTextSize(1);
  outlinedString(gfx, "SUHU", 66, 98, C_CYAN, C_BLACK);
  gfx.setFont(&fonts::FreeSansBold18pt7b);
  outlinedString(gfx, tempText, 66, 122, tempValid ? C_YELLOW : C_GREY, C_BLACK);

  // Right readout: phone battery, mirrored around x=120.
  char battery[16];
  if (phoneBattery >= 0) snprintf(battery, sizeof(battery), "%d%%", phoneBattery);
  else strcpy(battery, "--%");
  gfx.setFont(&fonts::Font2); gfx.setTextSize(1);
  outlinedString(gfx, "HP", 174, 98, C_CYAN, C_BLACK);
  gfx.setFont(&fonts::FreeSansBold18pt7b);
  outlinedString(gfx, battery, 174, 122,
                 phoneBattery >= 20 ? C_WHITE : (phoneBattery >= 0 ? C_RED : C_GREY), C_BLACK);

  // Clock — bottom centre, the largest element so it reads from a glance.
  char clock[8]; getClock(clock, sizeof(clock));
  strncpy(lastRenderedClock, clock, sizeof(lastRenderedClock) - 1);
  lastRenderedClock[sizeof(lastRenderedClock) - 1] = 0;
  gfx.setFont(&fonts::FreeSansBold18pt7b);
  outlinedString(gfx, clock, 120, 186, C_WHITE, C_BLACK);
}

// The Pacman ring animates at ~18 fps, so the 57k-pixel artwork cannot be
// rebuilt in software every frame. One cached copy of the CURRENT background
// is kept instead (the ESP32-C3 has no PSRAM, so RAM only fits a single
// 240x240 16-bit buffer). pushSprite from RAM is a straight memory copy, fast
// enough for the frame rate; the scratch canvas below stays 8-bit for RAM.
LGFX_Sprite bgCache(&tft);
int8_t bgCachePhase = -1;  // -1 = nothing cached, 0 = calm, 1..5 = strike phases

void ensureBackgroundCache(uint8_t phase) {
  if ((int8_t)phase == bgCachePhase) return;
  if (!bgCache.getBuffer()) {
    bgCache.setColorDepth(16);
    if (!bgCache.createSprite(240, 240)) return;  // no cache: fall back to direct draw
  }
  if (phase) drawLightningStrike(bgCache, phase);
  else drawDashboardBackground(bgCache);
  bgCachePhase = (int8_t)phase;
}

void renderDashboardFrame() {
  const uint8_t phase = lightningActive ? lightningFrame : 0;
  ensureBackgroundCache(phase);
  if (bgCache.getBuffer()) bgCache.pushSprite(&dashboardSprite, 0, 0);
  else if (phase) drawLightningStrike(dashboardSprite, phase);
  else drawDashboardBackground(dashboardSprite);
  drawPacmanRing(dashboardSprite);
  drawDashboardWidgets(dashboardSprite);
  dashboardSprite.pushSprite(0, 0);
}

const int PACMAN_PATCH_SIZE = 32;

bool drawPacmanPatch(int centerX, int centerY, bool drawHead) {
  if (!pacmanPatchReady) return false;
  const uint8_t phase = lightningActive ? lightningFrame : 0;
  ensureBackgroundCache(phase);
  if (!bgCache.getBuffer()) return false;

  const int left = centerX - PACMAN_PATCH_SIZE / 2;
  const int top = centerY - PACMAN_PATCH_SIZE / 2;
  const uint16_t* background = (const uint16_t*)bgCache.getBuffer();
  for (int y = 0; y < PACMAN_PATCH_SIZE; ++y) {
    for (int x = 0; x < PACMAN_PATCH_SIZE; ++x) {
      const int screenX = left + x;
      const int screenY = top + y;
      const uint16_t color = screenX >= 0 && screenX < 240 && screenY >= 0 && screenY < 240
        ? background[screenY * 240 + screenX] : C_BLACK;
      pacmanPatchSprite.drawPixel(x, y, color);
    }
  }

  for (int16_t deg = -PACMAN_LIMIT; deg <= PACMAN_LIMIT; deg += DOT_STEP) {
    const int index = dotIndexOf(deg) & 0xFF;
    if (dotEaten[index]) continue;
    const int dotX = halfRingX((float)deg), dotY = halfRingY((float)deg);
    if (inTitleBox(dotX, dotY, PACMAN_DOT_RADIUS)) continue;
    if (dotX + PACMAN_DOT_RADIUS < left || dotX - PACMAN_DOT_RADIUS >= left + PACMAN_PATCH_SIZE ||
        dotY + PACMAN_DOT_RADIUS < top || dotY - PACMAN_DOT_RADIUS >= top + PACMAN_PATCH_SIZE) continue;
    const uint8_t hue = (uint8_t)((deg + PACMAN_LIMIT) * 2);
    pacmanPatchSprite.fillCircle(dotX - left, dotY - top, PACMAN_DOT_RADIUS, hue565(hue));
  }

  if (drawHead) {
    const float travel = pacmanAngle * PACMAN_PI / 180.0f + pacmanDir * PACMAN_PI / 2.0f;
    const float dx = cosf(travel), dy = sinf(travel);
    const float px2 = -dy, py2 = dx;
    const int px = centerX - left, py = centerY - top;
    pacmanPatchSprite.fillCircle(px, py, PACMAN_BODY, C_YELLOW);
    const int mouth = PACMAN_MOUTH_OPEN ? 8 : 4;
    pacmanPatchSprite.fillTriangle(px, py,
      px + (int)(dx * (PACMAN_BODY + 3) + px2 * mouth), py + (int)(dy * (PACMAN_BODY + 3) + py2 * mouth),
      px + (int)(dx * (PACMAN_BODY + 3) - px2 * mouth), py + (int)(dy * (PACMAN_BODY + 3) - py2 * mouth),
      PACMAN_MOUTH_COLOR);
    pacmanPatchSprite.fillCircle(px + (int)(-dy * 4 - dx * 3), py + (int)(dx * 4 - dy * 3), 2, C_BLACK);
  }
  pacmanPatchSprite.pushSprite(left, top);
  return true;
}

void drawDashboard() {
  screenMode = DASHBOARD;
  if (!dashboardSpriteReady) {
    tft.fillScreen(C_NAVY);
    printCenter("SMART COCKPIT", 24, C_WHITE, 2);
    return;
  }
  renderDashboardFrame();
}

// The scene is static except for the strike and the blinking colon, so the
// canvas is only repainted when something actually changes. That keeps the SPI
// bus mostly idle and avoids the constant full-screen refresh flicker.
void updateDashboardAnimation() {
  if (screenMode != DASHBOARD || !dashboardSpriteReady) return;
  const unsigned long now = millis();
  bool fullRedraw = false;
  uint8_t frame = 0;  // 0 = calm frame
  if (!nextLightningAt) nextLightningAt = now + random(2500UL, 5500UL);
  if (!lightningActive && now >= nextLightningAt) {
    lightningActive = true; lightningStartedAt = now;
  }
  if (lightningActive) {
    const unsigned long elapsed = now - lightningStartedAt;
    if (elapsed < 60)       frame = 1;  // dim down
    else if (elapsed < 120) frame = 2;  // white-out strike
    else if (elapsed < 260) frame = 3;  // afterglow
    else if (elapsed < 320) frame = 4;  // re-strike
    else if (elapsed < 520) frame = 5;  // settle
    else { lightningActive = false; nextLightningAt = now + random(2500UL, 5500UL); }
  }
  if (frame != lightningLastFrame) {
    lightningLastFrame = frame;
    lightningFrame = frame;
    fullRedraw = true;
  }

  const int16_t oldAngle = pacmanAngle;
  const int8_t oldDirection = pacmanDir;
  const int oldX = halfRingX((float)oldAngle), oldY = halfRingY((float)oldAngle);
  const bool pacmanChanged = stepPacmanRing(now);
  const int newX = halfRingX((float)pacmanAngle), newY = halfRingY((float)pacmanAngle);
  if (pacmanDir != oldDirection || abs(pacmanAngle - oldAngle) > 4) fullRedraw = true;

  char currentClock[8];
  getClock(currentClock, sizeof(currentClock));
  if (strcmp(currentClock, lastRenderedClock) != 0) fullRedraw = true;

  if (fullRedraw) renderDashboardFrame();
  else if (pacmanChanged) {
    if (!drawPacmanPatch(oldX, oldY, false) || !drawPacmanPatch(newX, newY, true)) renderDashboardFrame();
  }
}

void drawWhatsAppIcon(int cx, int cy) {
  // White chat bubble with a handset glyph, recognizable even at 28 px.
  tft.fillCircle(cx, cy, 15, C_WHITE);
  tft.fillCircle(cx, cy, 12, C_GREEN);
  tft.fillTriangle(cx - 10, cy + 7, cx - 11, cy + 16, cx - 3, cy + 10, C_WHITE);
  tft.fillTriangle(cx - 8, cy + 8, cx - 8, cy + 12, cx - 4, cy + 9, C_GREEN);
  tft.drawLine(cx - 6, cy - 7, cx - 3, cy - 9, C_WHITE);
  tft.drawLine(cx - 3, cy - 9, cx + 1, cy - 4, C_WHITE);
  tft.drawLine(cx + 1, cy - 4, cx - 1, cy - 1, C_WHITE);
  tft.drawLine(cx - 1, cy - 1, cx + 4, cy + 4, C_WHITE);
  tft.drawLine(cx + 4, cy + 4, cx + 7, cy + 2, C_WHITE);
  tft.drawLine(cx + 7, cy + 2, cx + 9, cy + 6, C_WHITE);
  tft.drawLine(cx + 9, cy + 6, cx + 6, cy + 9, C_WHITE);
  tft.drawLine(cx + 6, cy + 9, cx + 1, cy + 7, C_WHITE);
  tft.drawLine(cx + 1, cy + 7, cx - 4, cy + 2, C_WHITE);
  tft.drawLine(cx - 4, cy + 2, cx - 6, cy - 3, C_WHITE);
}

void drawWrappedWhatsAppText(const char* message) {
  size_t messageLength = strlen(message);
  const uint8_t textSize = messageLength > 54 ? 1 : 2;
  const int charsPerLine = textSize == 1 ? 27 : 18;
  const int lineHeight = textSize == 1 ? 13 : 18;
  const int maxLines = textSize == 1 ? 7 : 5;
  char remaining[100];
  strncpy(remaining, message, sizeof(remaining) - 1);
  remaining[sizeof(remaining) - 1] = 0;

  tft.setFont(&fonts::Font2);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_WHITE, C_BLACK);
  tft.setTextSize(textSize);
  const int firstLineY = textSize == 1 ? 104 : 105;
  for (int lineNumber = 0; lineNumber < maxLines && remaining[0]; ++lineNumber) {
    const int length = strlen(remaining);
    int cut = length > charsPerLine ? charsPerLine : length;
    if (length > charsPerLine) {
      while (cut > 0 && remaining[cut] != ' ') --cut;
      if (cut == 0) cut = charsPerLine;
    }
    char line[34];
    strncpy(line, remaining, cut);
    line[cut] = 0;
    tft.drawString(line, 120, firstLineY + lineNumber * lineHeight);
    int next = cut;
    while (remaining[next] == ' ') ++next;
    memmove(remaining, remaining + next, strlen(remaining + next) + 1);
  }
}

void drawWhatsApp() {
  screenMode = WHATSAPP;
  roundFrame(C_GREEN);
  tft.fillRoundRect(22, 27, 196, 186, 24, C_PANEL);
  tft.fillRoundRect(30, 35, 180, 48, 20, C_GREEN);
  drawWhatsAppIcon(52, 59);

  char sender[32];
  strncpy(sender, whatsappSender, sizeof(sender) - 1);
  sender[sizeof(sender) - 1] = 0;
  tft.setFont(&fonts::FreeSansBold9pt7b);
  tft.setTextSize(1);
  if (tft.textWidth(sender) > 148) {
    tft.setFont(&fonts::Font2);
    tft.setTextSize(1);
    if (tft.textWidth(sender) > 148) sender[19] = 0;
  }
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_WHITE, C_GREEN);
  tft.drawString(sender, 132, 59);

  tft.fillRoundRect(30, 91, 180, 105, 14, C_BLACK);
  drawWrappedWhatsAppText(whatsappMessage);
}

// Read time scales with message length: 3 s base plus 0.5 s per character
// (clamped to 6..15 s) so short messages stay up long enough and long ones
// linger, comfortably readable while driving without blocking the dashboard
// forever.
unsigned long whatsappDurationFor(const char* message) {
  const unsigned long chars = strlen(message);
  unsigned long ms = 3000UL + (chars * 1000UL) / 2UL;
  if (ms < WHATSAPP_DURATION_MIN) ms = WHATSAPP_DURATION_MIN;
  if (ms > WHATSAPP_DURATION_MAX) ms = WHATSAPP_DURATION_MAX;
  return ms;
}
// ---------------------------------------------------------------------------
// LIVE Google Maps style navigation screen (240x240 round panel).
// GPS telemetry mode contains no synthetic street map. Google Maps routes
// require an authorized navigation data integration.
// ---------------------------------------------------------------------------
#define C_ROUTE    0x051F   // Google Maps navigation blue
#define C_MAP_BG   0xEF5C   // map land colour
#define C_MAP_PARK 0xB666   // park / green area
#define C_MAP_BLK  0xFFBE   // building block
#define C_MAP_RD   0xFFFF   // white road
#define C_MAP_CAS  0xCD1B   // road casing
#define C_MAP_WAT  0x861B   // water
#define C_BANNER   0x1C07   // Google Maps guidance green #188038
#define C_BANNER_SUB 0xE7BD // pale green sub-text #E6F4EA
#define C_BANNER_DIM 0x9E94 // dimmed icon green while pulsing
#define C_PILL_TEXT 0x3A08  // #3C4043
#define C_PILL_MUTED 0x8431 // #80868B

// Manoeuvre vocabulary (also understood by the Android app and manual BLE tests).
const char* const MAP_MANEUVER_KEYS[] = {
  "SLIGHT_LEFT", "SLIGHT_RIGHT", "EXIT_LEFT", "EXIT_RIGHT",
  "KEEP_LEFT", "KEEP_RIGHT", "TURN_LEFT", "TURN_RIGHT",
  "SHARP_LEFT", "SHARP_RIGHT", "UTURN", "ROUNDABOUT", "MERGE",
  "ARRIVE", "STRAIGHT", "RAMP_LEFT", "RAMP_RIGHT"
};
const char* const MAP_MANEUVER_LABELS[] = {
  "KIRI SEDIKIT", "KANAN SEDIKIT", "KELUAR KIRI", "KELUAR KANAN",
  "AGAK KE KIRI", "AGAK KE KANAN", "BELOK KIRI", "BELOK KANAN",
  "TAJAM KIRI", "TAJAM KANAN", "PUTAR BALIK", "BUNDARAN", "GABUNG JALAN",
  "SAMPAI TUJUAN", "LANJUT LURUS", "TORA KIRI", "TORA KANAN"
};
const uint8_t MAP_MANEUVER_COUNT = sizeof(MAP_MANEUVER_KEYS) / sizeof(MAP_MANEUVER_KEYS[0]);

const char* maneuverLabel() {
  for (uint8_t i = 0; i < MAP_MANEUVER_COUNT; ++i) {
    if (strcmp(mapManeuver, MAP_MANEUVER_KEYS[i]) == 0) return MAP_MANEUVER_LABELS[i];
  }
  // Legacy payloads (DIR= only) or the short direction keys themselves.
  if (strcmp(mapDirection, "LEFT") == 0 || strcmp(mapDirection, "TURN_LEFT") == 0) return "BELOK KIRI";
  if (strcmp(mapDirection, "RIGHT") == 0) return "BELOK KANAN";
  if (strcmp(mapDirection, "UTURN") == 0) return "PUTAR BALIK";
  return "MENUNGGU ARAHAN";
}

void parseDistanceMeters(const char* text, int* outMeters, float* outRaw) {
  if (!text || !text[0]) { *outMeters = -1; *outRaw = 0.0f; return; }
  const float value = strtof(text, nullptr);
  bool km = false, mi = false;
  for (const char* p = text; *p; ++p) {
    const char c = (char)tolower((unsigned char)*p);
    if (c == 'k') km = true;
    else if (c == 'm') {
      if (p[1] && (tolower((unsigned char)p[1]) == 'i')) mi = true;
    }
  }
  float meters = value;
  if (km) meters = value * 1000.0f;
  else if (mi) meters = value * 1609.344f;
  if (meters < 0) meters = 0;
  *outRaw = meters;
  *outMeters = (int)(meters + 0.5f);
}

void formatDistanceMeters(int meters, char* buf, size_t size) {
  if (meters < 0) { snprintf(buf, size, "--"); return; }
  if (meters >= 1000) snprintf(buf, size, "%d,%d km", meters / 1000, (meters % 1000) / 100);
  else snprintf(buf, size, "%d m", ((meters + 5) / 10) * 10);
}

const char* distanceText() {
  static char buf[24];
  if (mapDistMeters >= 0) { formatDistanceMeters(mapDistMeters, buf, sizeof(buf)); return buf; }
  if (mapDistance[0]) return mapDistance;
  return "--";
}

// "12m" -> "12 mnt"; "1j 5m" stays as sent by the phone.
const char* etaText() {
  static char buf[24];
  if (!mapEta[0]) return "";
  const size_t len = strlen(mapEta);
  if (mapEta[len - 1] == 'm' && strchr(mapEta, 'j') == nullptr) {
    snprintf(buf, sizeof(buf), "%.*s mnt", (int)(len - 1), mapEta);
    return buf;
  }
  return mapEta;
}

const char* nextManeuverWord() {
  if (strstr(mapNextManeuver, "UTURN")) return "putar balik";
  if (strstr(mapNextManeuver, "LEFT")) return "kiri";
  if (strstr(mapNextManeuver, "RIGHT")) return "kanan";
  if (strcmp(mapNextManeuver, "ROUNDABOUT") == 0) return "bundaran";
  if (strcmp(mapNextManeuver, "ARRIVE") == 0) return "tiba";
  return "lurus";
}



// Filled arrow head at (tipX, tipY) pointing along (dx, dy) (unit vector).
void drawArrowHead(float tipX, float tipY, float dx, float dy, float size, uint16_t color) {
  const float px = -dy, py = dx;
  tft.fillTriangle((int)tipX, (int)tipY,
                   (int)(tipX - dx * size + px * size * 0.75f), (int)(tipY - dy * size + py * size * 0.75f),
                   (int)(tipX - dx * size - px * size * 0.75f), (int)(tipY - dy * size - py * size * 0.75f), color);
}

// Draw a white Google Maps style manoeuvre icon on the green banner;
// (cx, cy) is the icon centre, scale ~ 1 = 48 px tall. blinkOn=false draws
// it dimmed for the gentle pulse near a turn.
void drawManeuverIcon(int cx, int cy, const char* man, bool blinkOn) {
  const uint16_t col = blinkOn ? C_WHITE : C_BANNER_DIM;
  const int top = cy - 17, bot = cy + 18;
  auto upArrow = [&](int x, int yBase, int yTip, int w) {
    tft.fillRect(x - w / 2, yTip + 2, w, yBase - yTip, col);
    tft.fillTriangle(x, yTip, x - w, yTip + w * 3 / 2, x + w, yTip + w * 3 / 2, col);
  };
  const bool left = strstr(man, "LEFT") != nullptr;
  const char* key = man;
  if (strcmp(key, "ROUNDABOUT") == 0) {
    // Circle with a small entry stem and an exit arrow on the right.
    tft.drawCircle(cx, cy + 1, 13, col);
    tft.drawCircle(cx, cy + 1, 12, col);
    tft.fillRect(cx - 1, cy + 2, 4, 16, col);
    tft.fillRect(cx + 8, cy - 10, 4, 10, col);
    drawArrowHead(cx + 22.0f, cy - 12.0f, 1.0f, 0.0f, 7.0f, col);
    tft.fillRect(cx + 8, cy - 12, 13, 4, col);
  } else if (strcmp(key, "ARRIVE") == 0) {
    // Map pin.
    tft.fillCircle(cx, cy - 7, 11, col);
    tft.fillTriangle(cx - 10, cy - 1, cx + 10, cy - 1, cx, cy + 19, col);
    tft.fillCircle(cx, cy - 7, 5, C_BANNER);
    tft.fillCircle(cx, cy - 7, 2, col);
  } else if (strcmp(key, "MERGE") == 0 || strcmp(key, "STRAIGHT") == 0) {
    upArrow(cx, bot, top, 9);
    if (strcmp(key, "MERGE") == 0) {
      tft.fillTriangle(cx + 12, cy + 16, cx + 18, cy + 8, cx + 12, cy, col);
      tft.fillRect(cx + 12, cy + 1, 4, 15, col);
    }
  } else if (strcmp(key, "UTURN") == 0) {
    // U-turn: stem down, loop on top, arrow down on the left.
    tft.fillRect(cx + 8, cy - 4, 5, 23, col);
    tft.fillCircle(cx, cy - 4, 10, col);
    tft.fillRect(cx - 9, cy - 4, 4, 13, col);
    tft.fillCircle(cx - 1, cy - 4, 4, C_BANNER);
    tft.fillRect(cx - 4, cy - 4, 10, 23, C_BANNER);
    tft.fillRect(cx - 9, cy - 4, 5, 14, col);
    drawArrowHead(cx - 7.0f, cy + 16.0f, 0.0f, 1.0f, 8.0f, col);
  } else if (strcmp(key, "TURN_LEFT") == 0 || strcmp(key, "SLIGHT_LEFT") == 0 || strcmp(key, "SHARP_LEFT") == 0 || strcmp(key, "KEEP_LEFT") == 0 || strcmp(key, "EXIT_LEFT") == 0 || strcmp(key, "RAMP_LEFT") == 0) {
    const int bend = strcmp(key, "SLIGHT_LEFT") == 0 || strcmp(key, "KEEP_LEFT") == 0 || strcmp(key, "EXIT_LEFT") == 0 || strcmp(key, "RAMP_LEFT") == 0 ? 0 : (strcmp(key, "SHARP_LEFT") == 0 ? 2 : 1);
    const int stemX = cx + 8, armY = cy - 8 + bend * 3;
    if (bend == 0) {
      // straight-ish then a small diagonal left
      tft.fillRect(stemX, armY, 5, bot - armY, col);
      tft.drawLine(stemX, armY + 2, cx - 4, armY - 7, col);
      tft.drawLine(stemX + 1, armY + 2, cx - 3, armY - 7, col);
      tft.drawLine(stemX + 2, armY + 2, cx - 2, armY - 7, col);
      tft.drawLine(stemX + 3, armY + 2, cx - 1, armY - 7, col);
      tft.drawLine(stemX + 4, armY + 2, cx, armY - 7, col);
    } else if (bend == 2) {
      tft.fillRect(stemX, armY + 4, 5, bot - armY - 4, col);
      tft.fillCircle(stemX + 2, armY + 2, 4, col);
      tft.fillRect(cx - 8, armY, 20, 5, col);
    } else {
      tft.fillRect(stemX, armY, 5, bot - armY, col);
      tft.fillCircle(stemX - 3, armY, 5, col);
      tft.fillRect(cx - 8, armY - 2, 20, 5, col);
    }
    if (bend == 0) {
      drawArrowHead(cx - 8.0f, armY - 12.0f, -0.75f, -0.66f, 8.0f, col);
    } else if (bend == 2) {
      drawArrowHead(cx - 15.0f, armY + 2.0f, -1.0f, 0.0f, 8.0f, col);
    } else {
      drawArrowHead(cx - 15.0f, armY + 1.0f, -1.0f, 0.0f, 9.0f, col);
    }
  } else if (strcmp(key, "TURN_RIGHT") == 0 || strcmp(key, "SLIGHT_RIGHT") == 0 || strcmp(key, "SHARP_RIGHT") == 0 || strcmp(key, "KEEP_RIGHT") == 0 || strcmp(key, "EXIT_RIGHT") == 0 || strcmp(key, "RAMP_RIGHT") == 0) {
    const int bend = strcmp(key, "SLIGHT_RIGHT") == 0 || strcmp(key, "KEEP_RIGHT") == 0 || strcmp(key, "EXIT_RIGHT") == 0 || strcmp(key, "RAMP_RIGHT") == 0 ? 0 : (strcmp(key, "SHARP_RIGHT") == 0 ? 2 : 1);
    const int stemX = cx - 13, armY = cy - 8 + bend * 3;
    if (bend == 0) {
      tft.fillRect(stemX, armY, 5, bot - armY, col);
      tft.drawLine(stemX + 4, armY + 2, cx + 12, armY - 7, col);
      tft.drawLine(stemX + 3, armY + 2, cx + 11, armY - 7, col);
      tft.drawLine(stemX + 2, armY + 2, cx + 10, armY - 7, col);
      tft.drawLine(stemX + 1, armY + 2, cx + 9, armY - 7, col);
      tft.drawLine(stemX, armY + 2, cx + 8, armY - 7, col);
    } else if (bend == 2) {
      tft.fillRect(stemX, armY + 4, 5, bot - armY - 4, col);
      tft.fillCircle(stemX + 2, armY + 2, 4, col);
      tft.fillRect(cx - 12, armY, 20, 5, col);
    } else {
      tft.fillRect(stemX, armY, 5, bot - armY, col);
      tft.fillCircle(stemX + 7, armY, 5, col);
      tft.fillRect(cx - 12, armY - 2, 20, 5, col);
    }
    if (bend == 0) {
      drawArrowHead(cx + 16.0f, armY - 12.0f, 0.75f, -0.66f, 8.0f, col);
    } else if (bend == 2) {
      drawArrowHead(cx + 16.0f, armY + 2.0f, 1.0f, 0.0f, 8.0f, col);
    } else {
      drawArrowHead(cx + 16.0f, armY + 1.0f, 1.0f, 0.0f, 9.0f, col);
    }
  } else {
    upArrow(cx, bot, top, 9);
  }
  (void)left;
}

// Speed readout in a small white circle, bottom-left (design V2).
void drawLiveSpeed() {
  char buf[12];
  if (navSpeedKmh >= 0) snprintf(buf, sizeof(buf), "%d", (int)lroundf(navSpeedKmh));
  else strcpy(buf, "--");
  tft.fillCircle(36, 176, 20, C_WHITE);
  tft.setFont(&fonts::FreeSansBold12pt7b);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_PILL_TEXT); tft.setTextSize(1);
  tft.drawString(buf, 36, 171);
  tft.setFont(&fonts::Font2);
  tft.setTextColor(C_PILL_MUTED);
  tft.drawString("km/h", 36, 186);
}

// Road name for the banner: shorten "Jalan" and trim at a word boundary so it
// never clips mid-word the way the competitor listing does.
void bannerRoadText(char* out, size_t size) {
  const char* road = mapRoad[0] ? mapRoad : "Menunggu arahan HP";
  if (strncmp(road, "Jalan ", 6) == 0) snprintf(out, size, "Jl. %s", road + 6);
  else snprintf(out, size, "%s", road);
  tft.setFont(&fonts::FreeSans9pt7b);
  while (strlen(out) > 4 && tft.textWidth(out) > 118) {
    char* space = strrchr(out, ' ');
    if (!space || space == out) { out[strlen(out) - 1] = 0; continue; }
    *space = 0;
  }
}

void drawMaps() {
  screenMode = MAPS;
  lastMapArrowBlink = millis();

  // Show a real MapLibre/OpenStreetMap render received from the phone when available.
  // The frame is generated from map data, never captured from the phone screen.
  bool mapFrameDrawn = mapFrameAvailable && littlefsAvailable && tft.drawJpgFile(LittleFS, "/navmap.jpg", 0, 0, 240, 240);
  if (!mapFrameDrawn) {
    tft.fillScreen(C_MAP_BG);
    if (!navLive) {
      tft.setFont(&fonts::FreeSans9pt7b); tft.setTextDatum(MC_DATUM); tft.setTextSize(1);
      tft.setTextColor(C_PILL_TEXT);
      tft.drawString("Menunggu GPS HP", 120, 150);
    }
  }

  // --- Guidance banner (green, design V2): arrow + distance + road ---
  tft.fillRoundRect(28, 16, 184, 60, 14, C_BANNER);
  if (mapManeuver[0] || mapDirection[0])
    drawManeuverIcon(56, 46, mapManeuver[0] ? mapManeuver : mapDirection, mapArrowVisible);
  tft.setTextDatum(ML_DATUM);
  tft.setTextSize(1);
  tft.setFont(&fonts::FreeSansBold18pt7b);
  tft.setTextColor(C_WHITE);
  tft.drawString(distanceText(), 84, 37);
  char road[48];
  bannerRoadText(road, sizeof(road));
  tft.setFont(&fonts::FreeSans9pt7b);
  tft.setTextColor(C_BANNER_SUB);
  tft.drawString(road, 84, 61);

  // --- Chip for the manoeuvre after this one, when it follows within 1 km ---
  if (mapNextManeuver[0] && mapNextDistMeters > 0 && mapNextDistMeters <= 1000) {
    char chip[40], nextDist[16];
    formatDistanceMeters(mapNextDistMeters, nextDist, sizeof(nextDist));
    snprintf(chip, sizeof(chip), "Lalu %s - %s", nextManeuverWord(), nextDist);
    tft.setFont(&fonts::Font2);
    int chipW = tft.textWidth(chip) + 20;
    tft.fillRoundRect(120 - chipW / 2, 82, chipW, 20, 10, C_WHITE);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(C_PILL_TEXT);
    tft.drawString(chip, 120, 92);
  }

  drawLiveSpeed();

  // --- Bottom pill: duration, remaining distance, arrival clock ---
  const char* eta = etaText();
  if (eta[0] || mapRemainMeters >= 0 || mapArrive[0]) {
    char remain[16] = "";
    if (mapRemainMeters >= 0) formatDistanceMeters(mapRemainMeters, remain, sizeof(remain));
    char rest[40] = "";
    if (remain[0] && mapArrive[0]) snprintf(rest, sizeof(rest), " - %s - %s", remain, mapArrive);
    else if (remain[0]) snprintf(rest, sizeof(rest), " - %s", remain);
    else if (mapArrive[0]) snprintf(rest, sizeof(rest), " - %s", mapArrive);
    tft.fillRoundRect(62, 200, 148, 28, 14, C_WHITE);
    tft.setFont(&fonts::FreeSansBold9pt7b);
    const int etaW = eta[0] ? tft.textWidth(eta) : 0;
    tft.setFont(&fonts::Font2);
    const int restW = tft.textWidth(rest);
    int x = 136 - (etaW + restW) / 2;
    tft.setTextDatum(ML_DATUM);
    if (eta[0]) {
      tft.setFont(&fonts::FreeSansBold9pt7b);
      tft.setTextColor(C_BANNER);
      tft.drawString(eta, x, 214);
      x += etaW;
    }
    tft.setFont(&fonts::Font2);
    tft.setTextColor(C_PILL_TEXT);
    tft.drawString(rest, x, 214);
  }
}

void updateMapsAnimation() {
  if (screenMode != MAPS) return;
  // Drop back to the waiting state if the phone stops sending fixes (GPS lost
  // or BLE link dead) so the screen never shows a frozen fake position.
  if (navLive && lastNavFixMillis && millis() - lastNavFixMillis > 8000UL) {
    navLive = false;
    navSpeedKmh = -1.0f;
    navHeading = -1.0f;
    mapRedrawPending = true;
  }
  // A new live GPS fix arrived: repaint the map (it visibly moves/rotates).
  if (mapRedrawPending) {
    mapRedrawPending = false;
    mapArrowVisible = true;
    drawMaps();
    return;
  }
  const bool turnWarning = strstr(mapManeuver, "TURN") != nullptr ||
                           strstr(mapManeuver, "SHARP") != nullptr ||
                           strstr(mapManeuver, "UTURN") != nullptr ||
                           strcmp(mapDirection, "LEFT") == 0 ||
                           strcmp(mapDirection, "RIGHT") == 0 ||
                           strcmp(mapDirection, "UTURN") == 0;
  // Gentle pulse only in the last 50 m before the turn (design V2).
  if (!turnWarning || mapDistMeters < 0 || mapDistMeters > 50) {
    if (!mapArrowVisible) { mapArrowVisible = true; drawMaps(); }
    return;
  }
  const unsigned long now = millis();
  if (now - lastMapArrowBlink >= 450UL) {
    lastMapArrowBlink = now;
    mapArrowVisible = !mapArrowVisible;
    // Redraw only the icon area of the banner so the map does not tear.
    tft.fillRect(34, 22, 44, 48, C_BANNER);
    drawManeuverIcon(56, 46, mapManeuver[0] ? mapManeuver : mapDirection, mapArrowVisible);
  }
}
// Idle screens (wallpaper and Nailong) are shown only while the phone is
// disconnected. Temperature comes from the phone, so there is nothing
// meaningful to display there; the bottom pill was removed on purpose.

void drawWallpaperIdle() {
  screenMode = WALLPAPER;
  tft.fillScreen(C_BLACK);
  if (!tft.drawJpgFile(LittleFS, "/wall.jpg", 0, 0, 240, 240)) {
    tft.fillScreen(C_NAVY);
    printCenter("WALLPAPER ERROR", 112, C_RED, 2);
  }
}

void drawNailongIdleFrame(uint8_t frame) {
  if (!nailongAvailable) return;
  File file = LittleFS.open("/nailong.rgb565", FILE_READ);
  if (!file || !file.seek((size_t)frame * NAILONG_FRAME_BYTES)) {
    if (file) file.close();
    nailongAvailable = false;
    return;
  }

  screenMode = IDLE_ANIMATION;
  // The raw asset is little-endian RGB565 while the GC9A01 pixel stream is
  // big-endian.  Swap each word before writing it to the display.
  if (frame == 0) tft.fillScreen(C_BLACK);
  tft.startWrite();
  for (int y = 0; y < NAILONG_FRAME_HEIGHT; y += 12) {
    const int rows = min(12, (int)NAILONG_FRAME_HEIGHT - y);
    const size_t byteCount = (size_t)NAILONG_FRAME_WIDTH * rows * 2;
    if (file.read((uint8_t*)nailongPixelBuffer, byteCount) != byteCount) break;
    for (size_t i = 0; i < byteCount / 2; ++i) {
      const uint16_t pixel = nailongPixelBuffer[i];
      nailongPixelBuffer[i] = (pixel << 8) | (pixel >> 8);
    }
    tft.pushImage(NAILONG_FRAME_X, NAILONG_FRAME_Y + y, NAILONG_FRAME_WIDTH, rows, nailongPixelBuffer);
  }
  tft.endWrite();
  file.close();
}

void startIdleVisual() {
  idleNailongActive = false;
  nailongFrame = 0;
  idleVisualStarted = millis();
  lastNailongFrame = 0;
  if (wallpaperAvailable) drawWallpaperIdle();
  else if (nailongAvailable) { idleNailongActive = true; drawNailongIdleFrame(0); }
  else drawDashboard();
}

void updateIdleVisual() {
  if (bleConnected || screenMode == WHATSAPP) return;
  unsigned long now = millis();
  // Show the uploaded wallpaper first, then give the user a 9-second Nailong
  // animation break. The two idle visuals repeat while the phone is away.
  if (!idleNailongActive && nailongAvailable && now - idleVisualStarted >= (wallpaperAvailable ? 12000UL : 0UL)) {
    idleNailongActive = true;
    idleVisualStarted = now;
    nailongFrame = 0;
    lastNailongFrame = 0;
  }
  if (idleNailongActive) {
    if (now - lastNailongFrame >= 45UL) {
      lastNailongFrame = now;
      drawNailongIdleFrame(nailongFrame);
      nailongFrame = (nailongFrame + 1) % NAILONG_FRAME_COUNT;
    }
    if (wallpaperAvailable && now - idleVisualStarted >= 9000UL) {
      idleNailongActive = false;
      idleVisualStarted = now;
      drawWallpaperIdle();
    }
  }
}

void refreshScreen() {
  if (screenMode == WHATSAPP && (long)(millis() - whatsappUntil) < 0) drawWhatsApp();
  else if (!bleConnected) {
    if (idleNailongActive && nailongAvailable) drawNailongIdleFrame(nailongFrame);
    else if (wallpaperAvailable) drawWallpaperIdle();
    else if (nailongAvailable) { idleNailongActive = true; drawNailongIdleFrame(0); }
    else drawDashboard();
  }
  else if (mapsActive) drawMaps();
  else drawDashboard();
}

void initLittleFS() {
  // Preserve the existing wallpaper and bundled Nailong assets for BLE uploads and idle display.
  littlefsAvailable = LittleFS.begin(true);
  if (littlefsAvailable) {
    wallpaperAvailable = LittleFS.exists("/wall.jpg");
    mapFrameAvailable = LittleFS.exists("/navmap.jpg");
    File nailongFile = LittleFS.open("/nailong.rgb565", FILE_READ);
    nailongAvailable = nailongFile && nailongFile.size() >= NAILONG_FRAME_BYTES * NAILONG_FRAME_COUNT;
    if (nailongFile) nailongFile.close();
  } else Serial.println("LittleFS unavailable: check partition/filesystem upload");
}

void showWhatsApp(const char* payload) {
  char copy[142]; strncpy(copy, payload, sizeof(copy) - 1); copy[sizeof(copy) - 1] = 0;
  char* divider = strchr(copy, '|');
  if (divider) { *divider = 0; strncpy(whatsappSender, copy, sizeof(whatsappSender) - 1); whatsappSender[sizeof(whatsappSender)-1] = 0; strncpy(whatsappMessage, divider + 1, sizeof(whatsappMessage)-1); }
  else { strcpy(whatsappSender, "WhatsApp"); strncpy(whatsappMessage, copy, sizeof(whatsappMessage)-1); }
  whatsappMessage[sizeof(whatsappMessage)-1] = 0; whatsappUntil = millis() + whatsappDurationFor(whatsappMessage); drawWhatsApp();
}

class ServerCallbacks : public BLEServerCallbacks { void onConnect(BLEServer*) override { bleConnected = true; bluetoothDirty = true; Serial.println("BLE CONNECTED"); } void onDisconnect(BLEServer*) override { bleConnected = false; bluetoothDirty = true; Serial.println("BLE DISCONNECTED"); BLEDevice::startAdvertising(); } };
class StatusCallbacks : public BLECharacteristicCallbacks { void onWrite(BLECharacteristic* c) override { String s = c->getValue(); size_t n = s.length(); if (!n || n >= sizeof(pendingStatus)) return; portENTER_CRITICAL(&bleMux); memcpy(pendingStatus, s.c_str(), n); pendingStatus[n] = 0; newStatusReceived = true; portEXIT_CRITICAL(&bleMux); } };
class NavCallbacks : public BLECharacteristicCallbacks { void onWrite(BLECharacteristic* c) override { String s = c->getValue(); size_t n = s.length(); if (!n || n >= sizeof(pendingNavigation)) return; portENTER_CRITICAL(&bleMux); memcpy(pendingNavigation, s.c_str(), n); pendingNavigation[n] = 0; newNavigationReceived = true; portEXIT_CRITICAL(&bleMux); } };

void initBLE() {
  Serial.printf("BLE init: heap before stack=%u\n", ESP.getFreeHeap());
  BLEDevice::init(BLE_DEVICE_NAME);
  BLEDevice::setMTU(247);

  BLEServer* server = BLEDevice::createServer();
  if (!server) {
    Serial.printf("BLE INIT FAILED: createServer, heap=%u\n", ESP.getFreeHeap());
    return;
  }
  server->setCallbacks(new ServerCallbacks());
  BLEService* service = server->createService(SERVICE_UUID);
  if (!service) {
    Serial.printf("BLE INIT FAILED: createService, heap=%u\n", ESP.getFreeHeap());
    return;
  }

  BLECharacteristic* status = service->createCharacteristic(
      STATUS_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_NOTIFY);
  BLECharacteristic* nav = service->createCharacteristic(
      NAV_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  bleWallpaperTransferCharacteristic = service->createCharacteristic(
      WALLPAPER_TRANSFER_UUID, BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR);
  if (!status || !nav || !bleWallpaperTransferCharacteristic) {
    Serial.printf("BLE INIT FAILED: characteristic allocation, heap=%u\n", ESP.getFreeHeap());
    bleWallpaperTransferCharacteristic = nullptr;
    return;
  }

  status->addDescriptor(new BLE2902());
  status->setCallbacks(new StatusCallbacks());
  status->setValue("BAT=--;TIME=--;TEMP=--");
  nav->setCallbacks(new NavCallbacks());
  nav->setValue("READY");
  bleWallpaperTransferCharacteristic->setCallbacks(new WallpaperTransferCallbacks());
  bleWallpaperTransferCharacteristic->setValue("IDLE");

  service->start();
  BLEAdvertising* advertising = BLEDevice::getAdvertising();
  if (!advertising) {
    Serial.printf("BLE INIT FAILED: advertising allocation, heap=%u\n", ESP.getFreeHeap());
    return;
  }
  advertising->addServiceUUID(SERVICE_UUID);
  advertising->setScanResponse(true);
  BLEDevice::startAdvertising();
  Serial.printf("BLE ready; heap after stack=%u\n", ESP.getFreeHeap());
}

void processStatus(char* data) {
  bool displayChanged = false;
  char* token = strtok(data, ";");
  while (token) {
    while (*token == ' ') token++;
    if (strncmp(token, "BAT=", 4) == 0) { int b = atoi(token + 4); if (b >= 0 && b <= 100 && b != phoneBattery) { phoneBattery = b; displayChanged = true; } }
    else if (strncmp(token, "TIME=", 5) == 0) { int h, m, s = 0; if (sscanf(token + 5, "%d:%d:%d", &h, &m, &s) >= 2 && h >= 0 && h < 24 && m >= 0 && m < 60 && s >= 0 && s < 60) { phoneHour=h; phoneMinute=m; phoneSecond=s; lastPhoneTimeMillis=millis(); phoneTimeValid=true; } }
    else if (strncmp(token, "TEMP=", 5) == 0) { char* end; float t = strtof(token + 5, &end); if (end != token + 5 && *end == 0 && t >= TEMP_MIN && t <= TEMP_MAX && t != phoneTemperature) { phoneTemperature = t; displayChanged = true; } }
    else if (strncmp(token, "WA=", 3) == 0) { showWhatsApp(token + 3); return; }
    token = strtok(nullptr, ";");
  }
  if (displayChanged && screenMode != WHATSAPP) refreshScreen();
}

void processNav(char* data) {
  bool displayChanged = false;
  // Commands can now be sent separately: MAP=ON, then DIR=LEFT, DIST=350m,
  // then ROAD=Jl Sudirman. This also works in BLE tester apps without MTU setup.
  bool isMapCommand = strncmp(data, "MAP=", 4) == 0 || strncmp(data, "DIR=", 4) == 0 ||
                      strncmp(data, "DIST=", 5) == 0 || strncmp(data, "ROAD=", 5) == 0 ||
                      strncmp(data, "MANEUVER=", 9) == 0 || strncmp(data, "ETA=", 4) == 0 ||
                      strncmp(data, "REMAIN=", 7) == 0 || strncmp(data, "ARRIVE=", 7) == 0 ||
                      strncmp(data, "NEXT=", 5) == 0 || strncmp(data, "NEXTDIST=", 9) == 0 ||
                      strncmp(data, "NAV=", 4) == 0 || strncmp(data, "LAT=", 4) == 0 ||
                      strncmp(data, "LON=", 4) == 0 || strncmp(data, "SPD=", 4) == 0 ||
                      strncmp(data, "HDG=", 4) == 0 || strncmp(data, "ACC=", 4) == 0;
  if (!isMapCommand) {
    if (strcmp(navigationText, data) != 0) { strncpy(navigationText, data, sizeof(navigationText)-1); navigationText[sizeof(navigationText)-1]=0; displayChanged = true; }
    if (mapsActive) { mapsActive=false; displayChanged=true; }
    if (displayChanged && screenMode != WHATSAPP) drawDashboard(); return;
  }
  // A full NAV=ON payload omits NEXT/REMAIN/ARRIVE when they no longer apply;
  // clear stale values instead of showing the previous route's chip/pill.
  if (strncmp(data, "NAV=ON", 6) == 0) {
    if (!strstr(data, ";NEXT=")) { mapNextManeuver[0] = 0; mapNextDistMeters = -1; }
    if (!strstr(data, ";REMAIN=")) mapRemainMeters = -1;
    if (!strstr(data, ";ARRIVE=")) mapArrive[0] = 0;
  }
  char* token = strtok(data, ";");
  while (token) {
    if (strcmp(token, "MAP=ON") == 0 && !mapsActive) { mapsActive = true; displayChanged = true; }
    else if (strcmp(token, "MAP=OFF") == 0 && mapsActive) { mapsActive = false; displayChanged = true; }
    else if (strcmp(token, "NAV=ON") == 0) { if (!navLive) { navLive = true; mapsActive = true; displayChanged = true; } }
    else if (strcmp(token, "NAV=OFF") == 0) { if (navLive || mapsActive) { navLive = false; mapsActive = false; displayChanged = true; } mapManeuver[0] = 0; mapRoad[0] = 0; mapEta[0] = 0; mapArrive[0] = 0; mapNextManeuver[0] = 0; mapDistMeters = -1; mapRemainMeters = -1; mapNextDistMeters = -1; }
    else if (strncmp(token, "LAT=", 4) == 0) { double v = atof(token + 4); if (v != navLat) { navLat = v; lastNavFixMillis = millis(); mapsActive = true; displayChanged = true; mapRedrawPending = true; } }
    else if (strncmp(token, "LON=", 4) == 0) { double v = atof(token + 4); if (v != navLon) { navLon = v; lastNavFixMillis = millis(); mapsActive = true; displayChanged = true; mapRedrawPending = true; } }
    else if (strncmp(token, "SPD=", 4) == 0) { float v = strtof(token + 4, nullptr); if (v != navSpeedKmh) { navSpeedKmh = v; lastNavFixMillis = millis(); mapsActive = true; displayChanged = true; mapRedrawPending = true; } }
    else if (strncmp(token, "HDG=", 4) == 0) { float v = strtof(token + 4, nullptr); if (v != navHeading) { navHeading = v; lastNavFixMillis = millis(); mapsActive = true; displayChanged = true; mapRedrawPending = true; } }
    else if (strncmp(token, "ACC=", 4) == 0) { float v = strtof(token + 4, nullptr); if (v != navAccuracy) { navAccuracy = v; mapRedrawPending = true; } }
    else if (strncmp(token, "DIR=", 4) == 0 && strcmp(mapDirection, token+4) != 0) { strncpy(mapDirection, token+4, sizeof(mapDirection)-1); mapDirection[sizeof(mapDirection)-1]=0; mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "DIST=", 5) == 0 && strcmp(mapDistance, token+5) != 0) { strncpy(mapDistance, token+5, sizeof(mapDistance)-1); mapDistance[sizeof(mapDistance)-1]=0; parseDistanceMeters(mapDistance, &mapDistMeters, &mapDistRawM); mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "ROAD=", 5) == 0 && strcmp(mapRoad, token+5) != 0) { strncpy(mapRoad, token+5, sizeof(mapRoad)-1); mapRoad[sizeof(mapRoad)-1]=0; mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "MANEUVER=", 9) == 0 && strcmp(mapManeuver, token+9) != 0) { strncpy(mapManeuver, token+9, sizeof(mapManeuver)-1); mapManeuver[sizeof(mapManeuver)-1]=0; mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "ETA=", 4) == 0 && strcmp(mapEta, token+4) != 0) { strncpy(mapEta, token+4, sizeof(mapEta)-1); mapEta[sizeof(mapEta)-1]=0; mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "REMAIN=", 7) == 0) { int v; float raw; parseDistanceMeters(token + 7, &v, &raw); if (v != mapRemainMeters) { mapRemainMeters = v; mapsActive = true; displayChanged = true; } }
    else if (strncmp(token, "ARRIVE=", 7) == 0 && strcmp(mapArrive, token+7) != 0) { strncpy(mapArrive, token+7, sizeof(mapArrive)-1); mapArrive[sizeof(mapArrive)-1]=0; mapsActive = true; displayChanged = true; }
    else if (strncmp(token, "NEXTDIST=", 9) == 0) { int v; float raw; parseDistanceMeters(token + 9, &v, &raw); if (v != mapNextDistMeters) { mapNextDistMeters = v; mapsActive = true; displayChanged = true; } }
    else if (strncmp(token, "NEXT=", 5) == 0 && strcmp(mapNextManeuver, token+5) != 0) { strncpy(mapNextManeuver, token+5, sizeof(mapNextManeuver)-1); mapNextManeuver[sizeof(mapNextManeuver)-1]=0; mapsActive = true; displayChanged = true; }
    token = strtok(nullptr, ";");
  }
  if (displayChanged && screenMode != WHATSAPP) refreshScreen();
}

void processBLEData() {
  char status[160] = "", nav[260] = ""; bool gotStatus = false, gotNav = false;
  portENTER_CRITICAL(&bleMux); if (newStatusReceived) { memcpy(status,pendingStatus,sizeof(status)); newStatusReceived=false; gotStatus=true; } if (newNavigationReceived) { memcpy(nav,pendingNavigation,sizeof(nav)); newNavigationReceived=false; gotNav=true; } portEXIT_CRITICAL(&bleMux);
  status[sizeof(status)-1]=0; nav[sizeof(nav)-1]=0; if (gotStatus) processStatus(status); if (gotNav) processNav(nav);
}

void setup() {
  Serial.begin(115200); tft.init(); tft.setRotation(0);
  playBootAnimation();
  // An 8-bit 240x240 canvas needs ~58 KB instead of ~115 KB.  This leaves
  // headroom for BLE and LittleFS on ESP32-C3 boards without PSRAM.
  dashboardSprite.setColorDepth(8);
  dashboardSpriteReady = dashboardSprite.createSprite(240, 240);
  pacmanPatchSprite.setColorDepth(8);
  pacmanPatchReady = pacmanPatchSprite.createSprite(PACMAN_PATCH_SIZE, PACMAN_PATCH_SIZE);
  Serial.printf("Dashboard canvas: %s | Pacman patch: %s | heap: %u\n", dashboardSpriteReady ? "OK" : "FAILED", pacmanPatchReady ? "OK" : "FAILED", ESP.getFreeHeap());
  randomSeed((uint32_t)micros());
  initLittleFS();
  Serial.printf("Startup heap before BLE: %u\n", ESP.getFreeHeap());
  initBLE();
  startIdleVisual();
}

void loop() {
  processBLEData();
  if (bluetoothDirty) {
    bluetoothDirty = false;
    if (screenMode != WHATSAPP) {
      if (bleConnected) refreshScreen(); else startIdleVisual();
    } else drawBluetooth(207, 23);
  }
  if (wallpaperRefreshRequested) {
    wallpaperRefreshRequested = false;
    if (!bleConnected && screenMode != WHATSAPP) refreshScreen();
  }
  if (screenMode == WHATSAPP && (long)(millis() - whatsappUntil) >= 0) refreshScreen();
  updateDashboardAnimation();
  updateMapsAnimation();
  updateIdleVisual();
  delay(2);
}




