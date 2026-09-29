#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_system.h>
#include <esp_arduino_version.h>

// One sketch for ESP32-C3 (native USB) and classic ESP32 Dev Module V1.
// ESP32-C3: enable USB CDC On Boot. Classic ESP32: use the USB-UART port.
// Use the SAME Arduino-ESP32 package version for both boards.
// No credentials needed. No GPIOs are reconfigured.
//
// Serial Monitor: 115200 baud; send t to start a complete measurement.
// After BEGIN_TEST, keep the board and nearby objects still.
// Copy the complete log through END_TEST.
//
// Rows:
// AP,round,scan_start_ms,BSSID,channel,RSSI_dBm,"SSID"
// SCAN_END,round,reported_APs,printed_APs,duration_ms
// A missing BSSID means "not detected", NOT RSSI = 0.
// Failed scans must not be counted as successful non-detections.

#if defined(CONFIG_IDF_TARGET_ESP32C3)
  #define TEST_BOARD "ESP32-C3"
  #if !ARDUINO_USB_CDC_ON_BOOT
    #error Enable USB CDC On Boot for the ESP32-C3 native USB port.
  #endif
#elif defined(CONFIG_IDF_TARGET_ESP32)
  #define TEST_BOARD "ESP32-DevModule-V1"
#else
  #error This test is intended for ESP32-C3 or classic ESP32.
#endif

constexpr unsigned SCAN_ROUNDS = 20;
constexpr uint32_t CHANNEL_DWELL_MS = 400;
constexpr uint32_t BETWEEN_SCANS_MS = 1000;
constexpr uint32_t SETTLE_MS = 10000;

uint32_t runNumber = 0;
bool wifiReady = false;

// CSV quoting: preserve commas/quotes; replace control characters in SSIDs.
void printCsvString(const String &value) {
  Serial.print('"');
  for (size_t i = 0; i < value.length(); ++i) {
    const unsigned char c = (unsigned char)value[i];
    if (c == '"') Serial.print("\"\"");
    else if (c < 32 || c == 127) Serial.print(' ');
    else Serial.write(c);
  }
  Serial.print('"');
}

void printMetadata() {
  Serial.printf("META,board,%s\n", TEST_BOARD);
  Serial.printf("META,chip,%s\n", ESP.getChipModel());
  Serial.printf("META,revision,%u\n", (unsigned)ESP.getChipRevision());
  Serial.printf("META,arduino,%s\n", ESP_ARDUINO_VERSION_STR);
  Serial.printf("META,idf,%s\n", ESP.getSdkVersion());
  Serial.printf("META,cpu_mhz,%u\n", (unsigned)ESP.getCpuFreqMHz());
  Serial.printf("META,flash_bytes,%lu\n", (unsigned long)ESP.getFlashChipSize());
  Serial.printf("META,flash_mhz,%lu\n",
                (unsigned long)(ESP.getFlashChipSpeed() / 1000000UL));
  Serial.printf("META,device_mac,%s\n", WiFi.macAddress().c_str());
  Serial.printf("META,reset_reason,%d\n", (int)esp_reset_reason());
  Serial.printf("META,rounds,%u\n", SCAN_ROUNDS);
  Serial.println("META,scan_type,passive");
  Serial.println("META,show_hidden,1");
  Serial.printf("META,dwell_ms_per_channel,%lu\n", (unsigned long)CHANNEL_DWELL_MS);
  Serial.printf("META,pause_ms,%lu\n", (unsigned long)BETWEEN_SCANS_MS);
  wifi_country_t country = {};
  const esp_err_t err = esp_wifi_get_country(&country);
  if (err == ESP_OK) {
    Serial.printf("META,country,%.2s\n", country.cc);
    Serial.printf("META,first_channel,%u\n", (unsigned)country.schan);
    Serial.printf("META,channel_count,%u\n", (unsigned)country.nchan);
  } else {
    Serial.printf("META,country_error,%d\n", (int)err);
  }
}

void runTest() {
  if (!wifiReady) {
    Serial.println("ERROR,WiFi initialization failed; reset the board.");
    return;
  }
  ++runNumber;
  Serial.printf("\nBEGIN_TEST,%s,%lu\n", TEST_BOARD, (unsigned long)runNumber);
  printMetadata();
  Serial.println("INFO,Keep board still. Settling for 10 seconds.");
  delay(SETTLE_MS);

  // Discard one full warm-up scan on each board.
  Serial.println("INFO,Warmup scan");
  const int warmup = WiFi.scanNetworks(false, true, true, CHANNEL_DWELL_MS, 0);
  WiFi.scanDelete();
  if (warmup < 0) {
    esp_wifi_scan_stop();
    Serial.printf("ERROR,warmup_scan,%d\n", warmup);
    Serial.println("END_TEST,ABORTED");
    return;
  }
  delay(BETWEEN_SCANS_MS);

  unsigned successful = 0;
  const uint32_t testStarted = millis();
  Serial.println("COLUMNS,AP,round,scan_start_ms,BSSID,channel,RSSI_dBm,SSID");

  for (unsigned round = 1; round <= SCAN_ROUNDS; ++round) {
    const uint32_t scanStarted = millis();
    const int count = WiFi.scanNetworks(false, true, true, CHANNEL_DWELL_MS, 0);
    const uint32_t duration = millis() - scanStarted;

    if (count < 0) {
      esp_wifi_scan_stop();
      WiFi.scanDelete();
      Serial.printf("SCAN_ERROR,%u,%d\n", round, count);
      Serial.printf("END_TEST,ABORTED,successful_scans,%u\n", successful);
      return;  // Do not silently treat a failed scan as an empty result.
    }

    ++successful;
    // Arduino WiFi result getters use uint8_t indexes (0..255).
    const int printed = count > 256 ? 256 : count;
    if (count > printed) Serial.printf("WARNING,TRUNCATED,%u,%d\n", round, count);

    for (int i = 0; i < printed; ++i) {
      Serial.printf("AP,%u,%lu,%s,%ld,%ld,", round,
                    (unsigned long)(scanStarted - testStarted),
                    WiFi.BSSIDstr((uint8_t)i).c_str(),
                    (long)WiFi.channel((uint8_t)i),
                    (long)WiFi.RSSI((uint8_t)i));
      printCsvString(WiFi.SSID((uint8_t)i));
      Serial.println();
    }
    Serial.printf("SCAN_END,%u,%d,%d,%lu\n",
                  round, count, printed, (unsigned long)duration);
    WiFi.scanDelete();
    if (round < SCAN_ROUNDS) delay(BETWEEN_SCANS_MS);
  }

  Serial.printf("END_TEST,OK,%s,run,%lu,successful_scans,%u,elapsed_ms,%lu\n",
                TEST_BOARD, (unsigned long)runNumber, successful,
                (unsigned long)(millis() - testStarted));
  Serial.println("READY: send t for another test.");
}

void setup() {
  Serial.begin(115200);
  const uint32_t started = millis();
  while (!Serial && (uint32_t)(millis() - started) < 5000) delay(10);

  // Keep WiFi settings in RAM; do not overwrite stored network credentials.
  WiFi.persistent(false);
  if (WiFi.mode(WIFI_STA)) {
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(false, false);
    delay(200);
    wifiReady = WiFi.setSleep(false);
  }
  WiFi.setScanTimeout(20000);

  Serial.printf("\nWIFI_RX_COMPARE_V1,%s\n", TEST_BOARD);
  if (!wifiReady) Serial.println("ERROR,WiFi initialization failed");
  Serial.println("READY: send t to start 20 scans (about 2-3 minutes).");
}

void loop() {
  if (Serial.available()) {
    const char command = Serial.read();
    if (command == 't' || command == 'T') {
      runTest();
      // Discard commands accidentally queued during a running measurement.
      while (Serial.available()) Serial.read();
    }
  }
  delay(10);
}

