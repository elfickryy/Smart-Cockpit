#pragma once

#include <string>
#include <stdint.h>
#include <BLECharacteristic.h>
#include <LittleFS.h>

// BLE wallpaper packet format:
// START: [0x01][size uint32 little-endian]
// DATA:  [0x02][sequence uint16 little-endian][1..N JPEG bytes]
// END:   [0x03]
// The characteristic is readable; the phone reads the final OK:<bytes> or ERR:<reason>.
File bleWallpaperFile;
size_t bleWallpaperExpectedBytes = 0;
size_t bleWallpaperReceivedBytes = 0;
uint16_t bleWallpaperExpectedSequence = 0;
bool bleWallpaperTransferActive = false;
BLECharacteristic* bleWallpaperTransferCharacteristic = nullptr;
void setBleWallpaperResult(BLECharacteristic* characteristic, const char* result);

File bleMapFrameFile;
size_t bleMapFrameExpectedBytes = 0;
size_t bleMapFrameReceivedBytes = 0;
uint16_t bleMapFrameExpectedSequence = 0;
bool bleMapFrameTransferActive = false;

void failBleMapFrame(BLECharacteristic* characteristic, const char* reason) {
  if (bleMapFrameFile) bleMapFrameFile.close();
  if (LittleFS.exists("/navmap.tmp")) LittleFS.remove("/navmap.tmp");
  bleMapFrameTransferActive = false;
  bleMapFrameExpectedBytes = bleMapFrameReceivedBytes = 0;
  bleMapFrameExpectedSequence = 0;
  setBleWallpaperResult(characteristic, reason);
}

bool validateBleMapFrame() {
  File candidate = LittleFS.open("/navmap.tmp", FILE_READ);
  if (!candidate || candidate.size() < 4 || candidate.size() != bleMapFrameExpectedBytes || candidate.size() > 28 * 1024) {
    if (candidate) candidate.close();
    return false;
  }
  uint8_t start[2], end[2];
  bool valid = candidate.read(start, 2) == 2 && candidate.seek(candidate.size() - 2) && candidate.read(end, 2) == 2 &&
               start[0] == 0xFF && start[1] == 0xD8 && end[0] == 0xFF && end[1] == 0xD9;
  candidate.close();
  return valid;
}

bool commitBleMapFrame() {
  const bool hadFrame = LittleFS.exists("/navmap.jpg");
  if (hadFrame) {
    if (LittleFS.exists("/navmap.bak")) LittleFS.remove("/navmap.bak");
    if (!LittleFS.rename("/navmap.jpg", "/navmap.bak")) return false;
  }
  if (!LittleFS.rename("/navmap.tmp", "/navmap.jpg")) {
    if (hadFrame) LittleFS.rename("/navmap.bak", "/navmap.jpg");
    return false;
  }
  if (hadFrame) LittleFS.remove("/navmap.bak");
  return true;
}

bool handleBleMapFramePacket(BLECharacteristic* characteristic, const uint8_t* packet, size_t packetLength) {
  const uint8_t operation = packet[0];
  if (operation == 0x11) {
    if (packetLength != 5) { failBleMapFrame(characteristic, "ERR:MAP_START"); return true; }
    const uint32_t size = packet[1] | (static_cast<uint32_t>(packet[2]) << 8) |
                          (static_cast<uint32_t>(packet[3]) << 16) | (static_cast<uint32_t>(packet[4]) << 24);
    if (!littlefsAvailable || size < 4 || size > 28 * 1024) { failBleMapFrame(characteristic, "ERR:MAP_SIZE"); return true; }
    if (bleMapFrameFile) bleMapFrameFile.close();
    LittleFS.remove("/navmap.tmp");
    bleMapFrameFile = LittleFS.open("/navmap.tmp", FILE_WRITE);
    if (!bleMapFrameFile) { failBleMapFrame(characteristic, "ERR:MAP_OPEN"); return true; }
    bleMapFrameExpectedBytes = size; bleMapFrameReceivedBytes = 0; bleMapFrameExpectedSequence = 0; bleMapFrameTransferActive = true;
    setBleWallpaperResult(characteristic, "READY_MAP");
    return true;
  }
  if (operation == 0x12) {
    if (!bleMapFrameTransferActive || packetLength < 4) { failBleMapFrame(characteristic, "ERR:MAP_SESSION"); return true; }
    const uint16_t sequence = packet[1] | (static_cast<uint16_t>(packet[2]) << 8);
    const size_t bytes = packetLength - 3;
    if (sequence != bleMapFrameExpectedSequence || bytes > bleMapFrameExpectedBytes - bleMapFrameReceivedBytes) { failBleMapFrame(characteristic, "ERR:MAP_SEQUENCE"); return true; }
    if (bleMapFrameFile.write(packet + 3, bytes) != bytes) { failBleMapFrame(characteristic, "ERR:MAP_WRITE"); return true; }
    bleMapFrameReceivedBytes += bytes; ++bleMapFrameExpectedSequence;
    return true;
  }
  if (operation == 0x13) {
    if (packetLength != 1 || !bleMapFrameTransferActive || bleMapFrameReceivedBytes != bleMapFrameExpectedBytes) { failBleMapFrame(characteristic, "ERR:MAP_INCOMPLETE"); return true; }
    bleMapFrameFile.flush(); bleMapFrameFile.close();
    if (!validateBleMapFrame()) { failBleMapFrame(characteristic, "ERR:MAP_JPEG"); return true; }
    const size_t saved = bleMapFrameReceivedBytes;
    if (!commitBleMapFrame()) { failBleMapFrame(characteristic, "ERR:MAP_COMMIT"); return true; }
    bleMapFrameTransferActive = false; bleMapFrameExpectedBytes = bleMapFrameReceivedBytes = 0; bleMapFrameExpectedSequence = 0;
    mapFrameAvailable = true;
    char result[24]; snprintf(result, sizeof(result), "MAPOK:%u", static_cast<unsigned int>(saved));
    setBleWallpaperResult(characteristic, result);
    return true;
  }
  return false;
}

void setBleWallpaperResult(BLECharacteristic* characteristic, const char* result) {
  characteristic->setValue(result);
  Serial.printf("BLE wallpaper: %s\n", result);
}

void failBleWallpaper(BLECharacteristic* characteristic, const char* reason) {
  if (bleWallpaperFile) bleWallpaperFile.close();
  if (LittleFS.exists("/wall_ble.tmp")) LittleFS.remove("/wall_ble.tmp");
  bleWallpaperTransferActive = false;
  bleWallpaperExpectedBytes = 0;
  bleWallpaperReceivedBytes = 0;
  bleWallpaperExpectedSequence = 0;
  setBleWallpaperResult(characteristic, reason);
}

bool validateBleWallpaperJpeg() {
  File candidate = LittleFS.open("/wall_ble.tmp", FILE_READ);
  if (!candidate || candidate.size() < 4 || candidate.size() != bleWallpaperExpectedBytes ||
      candidate.size() > WALLPAPER_MAX_BYTES) {
    if (candidate) candidate.close();
    return false;
  }
  uint8_t start[2], end[2];
  bool valid = candidate.read(start, sizeof(start)) == sizeof(start) &&
               candidate.seek(candidate.size() - 2) &&
               candidate.read(end, sizeof(end)) == sizeof(end) &&
               start[0] == 0xFF && start[1] == 0xD8 &&
               end[0] == 0xFF && end[1] == 0xD9;
  candidate.close();
  return valid;
}

bool commitBleWallpaper() {
  const char* backupPath = "/wall_ble.bak";
  const bool hadWallpaper = LittleFS.exists("/wall.jpg");
  bool backupReady = !hadWallpaper;
  if (hadWallpaper) {
    if (LittleFS.exists(backupPath)) LittleFS.remove(backupPath);
    backupReady = LittleFS.rename("/wall.jpg", backupPath);
  }
  if (!backupReady) return false;
  if (!LittleFS.rename("/wall_ble.tmp", "/wall.jpg")) {
    if (hadWallpaper) LittleFS.rename(backupPath, "/wall.jpg");
    return false;
  }
  if (hadWallpaper) LittleFS.remove(backupPath);
  return true;
}

class WallpaperTransferCallbacks : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* characteristic) override {
    const uint8_t* packet = characteristic->getData();
    const size_t packetLength = characteristic->getLength();
    if (packet == nullptr || packetLength == 0) {
      setBleWallpaperResult(characteristic, "ERR:EMPTY");
      return;
    }

    const uint8_t operation = packet[0];
    if (operation >= 0x11 && operation <= 0x13) {
      handleBleMapFramePacket(characteristic, packet, packetLength);
      return;
    }
    if (operation == 0x01) {
      if (packetLength != 5) {
        failBleWallpaper(characteristic, "ERR:START_PACKET");
        return;
      }
      const uint32_t size = packet[1] |
                            (static_cast<uint32_t>(packet[2]) << 8) |
                            (static_cast<uint32_t>(packet[3]) << 16) |
                            (static_cast<uint32_t>(packet[4]) << 24);
      if (!littlefsAvailable || size < 4 || size > WALLPAPER_MAX_BYTES) {
        failBleWallpaper(characteristic, !littlefsAvailable ? "ERR:NO_FS" : "ERR:SIZE");
        return;
      }
      if (bleWallpaperFile) bleWallpaperFile.close();
      LittleFS.remove("/wall_ble.tmp");
      bleWallpaperFile = LittleFS.open("/wall_ble.tmp", FILE_WRITE);
      if (!bleWallpaperFile) {
        failBleWallpaper(characteristic, "ERR:OPEN");
        return;
      }
      bleWallpaperExpectedBytes = size;
      bleWallpaperReceivedBytes = 0;
      bleWallpaperExpectedSequence = 0;
      bleWallpaperTransferActive = true;
      setBleWallpaperResult(characteristic, "READY");
      return;
    }

    if (operation == 0x02) {
      if (!bleWallpaperTransferActive || packetLength < 4) {
        failBleWallpaper(characteristic, "ERR:NO_SESSION");
        return;
      }
      const uint16_t sequence = packet[1] |
                                (static_cast<uint16_t>(packet[2]) << 8);
      const size_t payloadBytes = packetLength - 3;
      if (sequence != bleWallpaperExpectedSequence ||
          payloadBytes > bleWallpaperExpectedBytes - bleWallpaperReceivedBytes) {
        failBleWallpaper(characteristic, "ERR:SEQUENCE");
        return;
      }
      const size_t written = bleWallpaperFile.write(
          packet + 3, payloadBytes);
      if (written != payloadBytes) {
        failBleWallpaper(characteristic, "ERR:WRITE");
        return;
      }
      bleWallpaperReceivedBytes += written;
      ++bleWallpaperExpectedSequence;
      return;
    }

    if (operation == 0x03) {
      if (packetLength != 1 || !bleWallpaperTransferActive ||
          bleWallpaperReceivedBytes != bleWallpaperExpectedBytes) {
        failBleWallpaper(characteristic, "ERR:INCOMPLETE");
        return;
      }
      bleWallpaperFile.flush();
      bleWallpaperFile.close();
      if (!validateBleWallpaperJpeg()) {
        failBleWallpaper(characteristic, "ERR:JPEG");
        return;
      }
      const size_t uploadedBytes = bleWallpaperReceivedBytes;
      if (!commitBleWallpaper()) {
        failBleWallpaper(characteristic, "ERR:COMMIT");
        return;
      }
      bleWallpaperTransferActive = false;
      bleWallpaperExpectedBytes = 0;
      bleWallpaperReceivedBytes = 0;
      bleWallpaperExpectedSequence = 0;
      wallpaperAvailable = true;
      wallpaperRefreshRequested = true;
      char result[24];
      snprintf(result, sizeof(result), "OK:%u", static_cast<unsigned int>(uploadedBytes));
      setBleWallpaperResult(characteristic, result);
      return;
    }

    failBleWallpaper(characteristic, "ERR:OPERATION");
  }
};
