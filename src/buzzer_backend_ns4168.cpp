#include "buzzer_backend.h"
#include "settings.h"

#if defined(BOARD_HAS_NS4168_AUDIO)

// NS4168 I2S class-D mono amplifier backend (Guition JC3248W535, VIEWE 7" P4).
// Unlike the ES8311 codec (ws_lcd_154) the NS4168 is a "dumb" amp: no I2C
// control interface, no MCLK input, no register setup. It derives its clocks
// from BCLK/LRCLK and plays whatever arrives on SDATA. Power saving is achieved by
// tearing down the I2S driver after an idle timeout - without BCLK the
// amplifier produces no output. Boards that wire the amp's CTRL pin to a GPIO
// define AUDIO_PA_CTRL: LOW = shutdown, HIGH = left channel (both carry the tone).

#include "audio_i2s_tx.h"
#include <math.h>

namespace {

// Audio parameters
constexpr uint32_t kSampleRate     = 16000;
constexpr size_t   kFramesPerChunk = 128;           // per DMA buffer
constexpr size_t   kChunkSamples   = kFramesPerChunk * 2;  // stereo
constexpr int16_t  kToneAmplitude  = 9000;
volatile int32_t   gPeak           = 0;

// Envelope for click-free transitions between tones
constexpr uint16_t kEnvMax  = 256;
constexpr uint16_t kEnvStep = 4;   // ~4ms full ramp at 16 kHz / 128 frames

// Idle timeout - shutdown audio pipeline after this much silence
constexpr uint32_t kIdleTimeoutMs = 1500;

// Audio lifecycle state
enum AudioState : uint8_t { AUDIO_OFF = 0, AUDIO_RUNNING };
volatile AudioState gAudioState = AUDIO_OFF;
volatile bool gShutdownRequested = false;
uint32_t gIdleStartMs = 0;

// Tone state - shared between main loop and audio task
volatile uint16_t gCurrentFreq  = 0;
volatile uint32_t gPhaseStep    = 0;
volatile uint16_t gTargetGain   = 0;
volatile uint16_t gCurrentGain  = 0;

// Internal state
bool     gI2sReady    = false;
volatile bool gTaskStarted = false;
uint32_t gPhase       = 0;
uint32_t gLastTonePhaseStep = 0;

int16_t  gWaveTable[256];
bool     gWaveReady = false;

// ----- helpers -----

void buildWaveTable() {
  if (gWaveReady) return;
  for (int i = 0; i < 256; i++)
    gWaveTable[i] = (int16_t)lroundf(sinf(2.0f * PI * i / 256.0f) * 32767.0f);
  gWaveReady = true;
}

void setAmpEnabled(bool on) {
#if defined(AUDIO_PA_CTRL)
  digitalWrite(AUDIO_PA_CTRL, on ? HIGH : LOW);
#else
  (void)on;
#endif
}

// ----- I2S -----

bool initI2s() {
  if (gI2sReady) return true;

  I2sTxConfig cfg = {};
  cfg.port         = AUDIO_I2S_PORT;
  cfg.sampleRate   = kSampleRate;
  cfg.mclk         = -1;          // NS4168 has no MCLK input
  cfg.bclk         = AUDIO_I2S_BCLK;
  cfg.lrc          = AUDIO_I2S_LRC;
  cfg.dout         = AUDIO_I2S_DOUT;
  cfg.dmaBufCount  = 6;
  cfg.dmaBufFrames = kFramesPerChunk;
  if (!i2sTxBegin(cfg)) {
    Serial.println("NS4168: I2S init failed");
    return false;
  }
  gI2sReady = true;
  return true;
}

// ----- tone generation -----

uint32_t phaseStepFor(uint16_t freq) {
  if (freq == 0) return 0;
  return (uint32_t)(((uint64_t)freq << 32) / kSampleRate);
}

void fillChunk(int16_t* out) {
  uint32_t step = gPhaseStep;
  if (step != 0) gLastTonePhaseStep = step;
  else step = gLastTonePhaseStep;

  for (size_t i = 0; i < kFramesPerChunk; i++) {
    uint16_t target = gTargetGain;
    if (gCurrentGain < target) {
      uint16_t next = gCurrentGain + kEnvStep;
      gCurrentGain = (next > target) ? target : next;
    } else if (gCurrentGain > target) {
      gCurrentGain = (gCurrentGain > kEnvStep + target)
                     ? (uint16_t)(gCurrentGain - kEnvStep)
                     : target;
    }

    int16_t sample = 0;
    if (gCurrentGain > 0 && step != 0) {
      uint8_t idx = (uint8_t)(gPhase >> 24);
      int32_t raw = gWaveTable[idx];
      int64_t scaled = (int64_t)raw * gPeak * gCurrentGain;
      sample = (int16_t)(scaled / ((int64_t)32767 * kEnvMax));
      gPhase += step;
    }
    out[i * 2]     = sample;
    out[i * 2 + 1] = sample;
  }
}

// ----- audio task -----
// Streams tones when requested, silence between tones.
// Exits cooperatively when gShutdownRequested is set.

void audioTask(void*) {
  static int16_t chunk[kChunkSamples];

  while (!gShutdownRequested) {
    fillChunk(chunk);
    i2sTxWrite(chunk, sizeof(chunk), 50);
  }

  gTaskStarted = false;    // the last thing it touches
  vTaskDelete(nullptr);
}

void ensureTaskStarted() {
  if (gTaskStarted) return;
  gShutdownRequested = false;
  BaseType_t ok = xTaskCreatePinnedToCore(
      audioTask, "buzzer_ns4168", 4096, nullptr, 1, nullptr, tskNO_AFFINITY);
  if (ok == pdPASS) {
    gTaskStarted = true;
  } else {
    Serial.println("NS4168: failed to start audio task");
  }
}

// ----- lifecycle management -----

// Amplifier settling time after I2S clocks appear. The NS4168 wakes from its
// clock-loss power-down when BCLK returns; let it stabilize on streamed
// silence before the first tone or the attack gets clipped.
constexpr uint32_t kAmpSettleMs = 30;

void shutdownAudio();

bool ensureAudioRunning() {
  if (gShutdownRequested) shutdownAudio();    // still pending: finish it first
  if (gShutdownRequested) return false;
  if (gAudioState == AUDIO_RUNNING) return true;

  if (!initI2s()) return false;
  ensureTaskStarted();
  if (!gTaskStarted) {           // nothing feeds the amp; the next sound tries again
    i2sTxEnd();
    gI2sReady = false;
    return false;
  }
  setAmpEnabled(true);

  // Let the amp settle while the task streams silence through DMA.
  delay(kAmpSettleMs);

  gAudioState = AUDIO_RUNNING;
  gIdleStartMs = 0;
  Serial.println("NS4168: audio activated");
  return true;
}

void shutdownAudio() {
  if (gAudioState == AUDIO_OFF) return;

  // Signal task to stop cooperatively
  gShutdownRequested = true;

  // Wait for task to finish current I2S write and self-exit
  if (gTaskStarted) {
    uint32_t waitStart = millis();
    while (gTaskStarted && (millis() - waitStart < 100)) {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
    // Still inside an I2S write: never delete it there, or while it deletes itself.
    // It ends on its own, and the next tick comes back here.
    if (gTaskStarted) return;
  }

  setAmpEnabled(false);

  // Tear down I2S - stopping BCLK puts the NS4168 into low-power mode
  if (gI2sReady) {
    i2sTxEnd();
    gI2sReady = false;
  }

  // Reset tone state
  gCurrentFreq = 0;
  gPhaseStep = 0;
  gTargetGain = 0;
  gCurrentGain = 0;
  gIdleStartMs = 0;
  gShutdownRequested = false;

  gAudioState = AUDIO_OFF;
  Serial.println("NS4168: audio shutdown");
}

}  // namespace

// ----- public API -----

void buzzerBackendInit() {
  if (gAudioState == AUDIO_RUNNING) return;   // set up already; it switches itself off when idle
#if defined(AUDIO_PA_CTRL)
  pinMode(AUDIO_PA_CTRL, OUTPUT);
  setAmpEnabled(false);
#endif
  buildWaveTable();
  gCurrentFreq = 0;
  gPhaseStep = 0;
  gTargetGain = 0;
  gCurrentGain = 0;
  gLastTonePhaseStep = 0;
  gAudioState = AUDIO_OFF;
  // Do NOT start I2S/task here - lazy init on first sound
}

void buzzerBackendApplyStep(uint16_t freq) {
  if (freq > 0) {
    gPeak = audioTonePeak(kToneAmplitude);
    if (!ensureAudioRunning()) return;
    gIdleStartMs = 0;  // reset idle timer
    if (gPhaseStep == 0) {
      gPhase = 0;  // new tone starting - reset phase for clean waveform
    }
  }
  gCurrentFreq = freq;
  gPhaseStep = phaseStepFor(freq);
  if (gPhaseStep != 0) gLastTonePhaseStep = gPhaseStep;
  gTargetGain = (freq > 0) ? kEnvMax : 0;
}

void buzzerBackendStop() {
  gCurrentFreq = 0;
  gPhaseStep = 0;
  gTargetGain = 0;
  // Envelope decays naturally in audio task.
  // Idle timer will be armed by buzzerBackendTick() once gCurrentGain reaches 0.
}

void buzzerBackendTick() {
  if (gAudioState != AUDIO_RUNNING) return;
  if (gShutdownRequested) { shutdownAudio(); return; }   // the task was still busy last time

  // Check if audio pipeline is idle (silence + envelope fully decayed)
  if (gTargetGain == 0 && gCurrentGain == 0) {
    if (gIdleStartMs == 0) {
      gIdleStartMs = millis();
    } else if (millis() - gIdleStartMs >= kIdleTimeoutMs) {
      shutdownAudio();
    }
  } else {
    gIdleStartMs = 0;  // sound is playing or envelope ramping
  }
}

void buzzerBackendShutdown() {
  // Force immediate silence (skip envelope ramp)
  gCurrentGain = 0;
  gTargetGain = 0;
  gPhaseStep = 0;
  gCurrentFreq = 0;
  shutdownAudio();
}

#endif // BOARD_HAS_NS4168_AUDIO
