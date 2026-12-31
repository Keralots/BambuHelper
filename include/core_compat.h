#pragma once
// Arduino-ESP32 2.x / 3.x+ API bridge. Code calls these, never the raw core API
// that changed between the two lines.

#include <Arduino.h>
#include <esp_arduino_version.h>
#include <WiFiClientSecure.h>
#include <esp_task_wdt.h>
#include <esp_ota_ops.h>

#define CORE_IS_V3 (ESP_ARDUINO_VERSION_MAJOR >= 3)
#if CORE_IS_V3
#include <esp_app_desc.h>
#endif

// --- Task watchdog: IDF 5 logs an error for every reset from an unsubscribed task ---
inline void compatWdtReset() {
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
}

// --- Core 0 idle watchdog off/on. From IDF 5 disableCore0WDT() leaves the idle
// hook behind, which then logs an error on every idle pass; changing the mask
// removes both. ---
inline void compatCore0Wdt(bool on) {
#if CORE_IS_V3
  esp_task_wdt_config_t cfg = {};
  cfg.timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000;
  cfg.idle_core_mask = on ? 1 : 0;   // the core only watches core 0 by default
  cfg.trigger_panic = true;
  esp_task_wdt_reconfigure(&cfg);
#else
  if (on) enableCore0WDT(); else disableCore0WDT();
#endif
}

// --- Running app descriptor (renamed in IDF 5) ---
inline const esp_app_desc_t* compatAppDesc() {
#if CORE_IS_V3
  return esp_app_get_description();
#else
  return esp_ota_get_app_description();
#endif
}

// --- Restart. On the ESP32-P4 esp_restart() resets the CPUs only: the display and
// SDIO DMA run on into the next boot, which now and then died of a store access
// fault. There the whole chip is reset; the ESP32-S31 scans its panel the same way. ---
#if defined(CONFIG_IDF_TARGET_ESP32P4) || defined(CONFIG_IDF_TARGET_ESP32S31)
#include <esp_rom_sys.h>
void panelFbPrepareRestart();
[[noreturn]] inline void compatRestart() {
  panelFbPrepareRestart();
  Serial.flush();
  esp_rom_software_reset_system();
  for (;;) {}
}
#else
inline void compatRestart() { ESP.restart(); }
#endif

// --- TLS root bundle (3.x needs its size) ---
extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");
#if CORE_IS_V3
extern const uint8_t rootca_crt_bundle_end[] asm("_binary_x509_crt_bundle_end");
#endif

inline void compatSetCaBundle(WiFiClientSecure& c) {
#if CORE_IS_V3
  c.setCACertBundle(rootca_crt_bundle_start,
                    (size_t)(rootca_crt_bundle_end - rootca_crt_bundle_start));
#else
  c.setCACertBundle(rootca_crt_bundle_start);
#endif
}

// --- LEDC: channel-addressed on both lines ---
inline bool compatLedcAttach(uint8_t pin, uint8_t ch, uint32_t freq, uint8_t res) {
#if CORE_IS_V3
  return ledcAttachChannel(pin, freq, res, ch);
#else
  ledcSetup(ch, freq, res);
  ledcAttachPin(pin, ch);
  return true;
#endif
}

inline void compatLedcWrite(uint8_t ch, uint32_t duty) {
#if CORE_IS_V3
  ledcWriteChannel(ch, duty);
#else
  ledcWrite(ch, duty);
#endif
}

// Buzzer tone with a free duty (tone() is fixed at 50 %). core2: channel 0, the
// one its tone() uses; core4 picks a free channel on the first call.
inline void compatPwmTone(uint8_t pin, uint32_t freq, uint8_t res, uint32_t duty) {
#if CORE_IS_V3
  if (!ledcChangeFrequency(pin, freq, res) && !ledcAttach(pin, freq, res)) return;
  ledcWrite(pin, duty);
#else
  ledcSetup(0, freq, res);
  ledcAttachPin(pin, 0);
  ledcWrite(0, duty);
#endif
}

inline void compatPwmToneStop(uint8_t pin) {
#if CORE_IS_V3
  ledcDetach(pin);
#else
  ledcWrite(0, 0);
  ledcDetachPin(pin);
#endif
}

inline void compatLedcDetach(uint8_t pin) {
#if CORE_IS_V3
  ledcDetach(pin);
#else
  ledcDetachPin(pin);
#endif
}
