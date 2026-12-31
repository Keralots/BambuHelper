// Tones over I2S through a codec on I2C (ES8311, ES8389) and an amplifier with an
// enable pin. The codec registers live behind audio_codec.h.
#include "buzzer_backend.h"
#include "settings.h"

#if AUDIO_HAS_I2C_CODEC

#include <Wire.h>
#include "audio_codec.h"
#include "audio_i2s_tx.h"
#include <math.h>

namespace {

// Audio parameters
constexpr uint32_t kSampleRate     = 16000;
constexpr size_t   kFramesPerChunk = 128;           // per DMA buffer
constexpr size_t   kChunkSamples   = kFramesPerChunk * 2;  // stereo
#ifndef AUDIO_TONE_PEAK
#define AUDIO_TONE_PEAK  9000
#endif
#ifndef AUDIO_PA_SETTLE_MS
#define AUDIO_PA_SETTLE_MS  100
#endif
constexpr int16_t  kToneAmplitude  = AUDIO_TONE_PEAK;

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
volatile int32_t  gPeak         = 0;

// Internal state
bool     gWireReady   = false;
bool     gI2sReady    = false;
bool     gCodecReady  = false;
volatile bool gTaskStarted = false;
bool     gAmpEnabled  = false;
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
  if (gAmpEnabled == on) return;
  digitalWrite(AUDIO_PA_CTRL, on ? HIGH : LOW);
  gAmpEnabled = on;
}

void ensureWire() {
  if (gWireReady) return;
  Wire.begin(AUDIO_I2C_SDA, AUDIO_I2C_SCL);
  Wire.setClock(400000);
  gWireReady = true;
}

// ----- I2S -----

bool initI2s() {
  if (gI2sReady) return true;

  I2sTxConfig cfg = {};
  cfg.port         = AUDIO_I2S_PORT;
  cfg.sampleRate   = kSampleRate;
  cfg.mclk         = AUDIO_I2S_MCLK;
  cfg.bclk         = AUDIO_I2S_BCLK;
  cfg.lrc          = AUDIO_I2S_LRC;
  cfg.dout         = AUDIO_I2S_DOUT;
  cfg.dmaBufCount  = 6;
  cfg.dmaBufFrames = kFramesPerChunk;
  if (!i2sTxBegin(cfg)) {
    Serial.println("Audio: I2S init failed");
    return false;
  }
  gI2sReady = true;
  return true;
}

bool initCodec() {
  if (gCodecReady) return true;
  ensureWire();

  Wire.beginTransmission(AUDIO_I2C_ADDR);
  if (Wire.endTransmission(true) != 0) {
    Serial.printf("Audio: codec not found on I2C 0x%02X\n", AUDIO_I2C_ADDR);
    return false;
  }
  if (!audioCodecStart()) {
    Serial.println("Audio: codec init failed");
    audioCodecStandby();
    return false;
  }
  gCodecReady = true;
  Serial.println("Audio: codec initialized");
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
      audioTask, "buzzer_codec", 4096, nullptr, 1, nullptr, tskNO_AFFINITY);
  if (ok == pdPASS) {
    gTaskStarted = true;
  } else {
    Serial.println("Audio: failed to start audio task");
  }
}

// ----- lifecycle management -----

// PA amplifier settling time after power-on.
// Coupling capacitors need to charge before clean audio output. 30 ms proved
// too short on hardware: the first tone after an idle teardown had its attack
// audibly clipped while immediately repeated sounds played fine. The delay is
// invisible to melody timing (buzzer.cpp arms the step timer after this
// returns), it only postpones the first sound's onset.
constexpr uint32_t kPaSettleMs = AUDIO_PA_SETTLE_MS;

// The task must be gone, or never started.
void releaseHardware() {
  // Disable PA before I2S teardown (envelope already at 0, no pop)
  setAmpEnabled(false);

  // Tear down I2S
  if (gI2sReady) {
    i2sTxEnd();
    gI2sReady = false;
  }

  // Put codec in standby for real power savings
  // Do NOT call Wire.end() - shared with the touch controller
  if (gCodecReady) {
    audioCodecStandby();
    gCodecReady = false;
  }
}

void shutdownAudio();

bool ensureAudioRunning() {
  if (gShutdownRequested) shutdownAudio();    // still pending: finish it first
  if (gShutdownRequested) return false;
  if (gAudioState == AUDIO_RUNNING) return true;

  if (!initI2s()) return false;
  bool ok = initCodec();
  if (ok) {
    setAmpEnabled(true);
    ensureTaskStarted();
    ok = gTaskStarted;
  }
  if (!ok) {              // the next sound tries again from scratch
    releaseHardware();
    return false;
  }

  // Let PA settle while task streams silence through DMA.
  // Without this, the first ~30ms of audio is muffled/cut.
  delay(kPaSettleMs);

  gAudioState = AUDIO_RUNNING;
  gIdleStartMs = 0;
  Serial.println("Audio: audio activated");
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

  releaseHardware();

  // Reset tone state
  gCurrentFreq = 0;
  gPhaseStep = 0;
  gTargetGain = 0;
  gCurrentGain = 0;
  gIdleStartMs = 0;
  gShutdownRequested = false;

  gAudioState = AUDIO_OFF;
  Serial.println("Audio: audio shutdown");
}

}  // namespace

// ----- for the codec drivers -----

bool audioCodecWrite(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(AUDIO_I2C_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission(true) == 0;
}

bool audioCodecRead(uint8_t reg, uint8_t& val) {
  Wire.beginTransmission(AUDIO_I2C_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {
    Wire.beginTransmission(AUDIO_I2C_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(true) != 0) return false;
  }
  if (Wire.requestFrom((uint8_t)AUDIO_I2C_ADDR, (uint8_t)1, (uint8_t)true) != 1) return false;
  val = Wire.read();
  return true;
}

// ----- public API -----

void buzzerBackendInit() {
  if (gAudioState == AUDIO_RUNNING) return;   // set up already; it switches itself off when idle
  pinMode(AUDIO_PA_CTRL, OUTPUT);
  digitalWrite(AUDIO_PA_CTRL, LOW);
  gAmpEnabled = false;
  buildWaveTable();
  gCurrentFreq = 0;
  gPhaseStep = 0;
  gTargetGain = 0;
  gCurrentGain = 0;
  gLastTonePhaseStep = 0;
  gAudioState = AUDIO_OFF;
  // Do NOT start I2S/codec/task here - lazy init on first sound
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

#endif // AUDIO_HAS_I2C_CODEC
