#include "buzzer_backend.h"
#include "buzzer.h"
#include "settings.h"
#include "config.h"
#include "core_compat.h"

// Boards whose buzzer is not a plain GPIO have their own backends: the I2S
// audio boards (ES8311 codec, NS4168 amp) and the IO-expander one.
#if !defined(BOARD_HAS_ES8311_AUDIO) && !defined(BOARD_HAS_NS4168_AUDIO) && \
    !BUZZER_BACKEND_TCA9554

// CYD ESP32-32E clone: the speaker amp (FM8002E) is gated by a control pin on
// GPIO4 that is ACTIVE LOW - per lcdwiki "Audio enable signal, low level
// enable, high level disable". Hold it low for the whole time the buzzer is
// enabled instead of toggling per tone - amp power-up takes ~100ms, which
// would swallow short beeps. This matches the classic CYD experience, whose
// amp is hardwired on.
static void cyd32eAmpEnable(bool on) {
#if defined(DISPLAY_CYD)
  if (!dispSettings.cyd32eVariant) return;
  pinMode(CYD32E_AMP_EN_PIN, OUTPUT);
  digitalWrite(CYD32E_AMP_EN_PIN, on ? LOW : HIGH);
#else
  (void)on;
#endif
}

// tone() always runs at 50 % duty, the loudest a passive buzzer gets. A shorter
// pulse is quieter: its fundamental follows sin(pi * duty).
static const uint8_t PWM_BITS = 12;   // the finest that still reaches the 4 kHz click
static uint8_t pwmPin = 0;   // pin the PWM drives now, 0 = none

static uint32_t pwmDuty() {
  return (uint32_t)lroundf(asinf(audioAmplitude()) / (float)M_PI * (1 << PWM_BITS));
}

// Touches only a pin that is sounding: with the buzzer off the pin may be in other use.
static void toneOff() {
  if (!pwmPin) return;
  compatPwmToneStop(pwmPin);
  pinMode(pwmPin, OUTPUT);
  digitalWrite(pwmPin, LOW);
  pwmPin = 0;
}

static void toneOn(uint16_t freq) {
  if (pwmPin != buzzerSettings.pin) toneOff();
  pwmPin = buzzerSettings.pin;
  compatPwmTone(pwmPin, freq, PWM_BITS, pwmDuty());
}

void buzzerBackendInit() {
  sanitizeBuzzerPin();
  if (buzzerSettings.pin == 0) {
    // No usable tone pin: park the 32E amp muted so GPIO4 doesn't float
    cyd32eAmpEnable(false);
    return;
  }
  pinMode(buzzerSettings.pin, OUTPUT);
  digitalWrite(buzzerSettings.pin, LOW);
  cyd32eAmpEnable(true);
}

void buzzerBackendApplyStep(uint16_t freq) {
  if (buzzerSettings.pin == 0) return;
  if (freq > 0) toneOn(freq);
  else          toneOff();
}

void buzzerBackendStop() {
  toneOff();
  sanitizeBuzzerPin();
}

void buzzerBackendTick() {
}

void buzzerBackendShutdown() {
  buzzerBackendStop();
  cyd32eAmpEnable(false);
}

#endif // !BOARD_HAS_ES8311_AUDIO && !BOARD_HAS_NS4168_AUDIO
