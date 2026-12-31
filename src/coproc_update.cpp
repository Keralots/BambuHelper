#include "coproc_update.h"

#if WIFI_VIA_COPROCESSOR

#include <WiFi.h>
#include <esp_hosted_host_fw_ver.h>
#include <miniz.h>
#include <algorithm>
#include <memory>
#include <new>
#include "esp32-hal-hosted.h"
#include "wifi_manager.h"

// COPROC_DRY_RUN: everything but the calls that change the WiFi chip.
#ifndef COPROC_DRY_RUN
#define COPROC_DRY_RUN 0
#endif

// coproc/README.md says how to replace the file. It must match the host side.
static_assert(ESP_HOSTED_VERSION_MAJOR_1 == 2 && ESP_HOSTED_VERSION_MINOR_1 == 13 && ESP_HOSTED_VERSION_PATCH_1 == 1,
              "coproc/ holds the WiFi chip firmware 2.13.1, the Arduino core wants another version");
extern const uint8_t c6Start[] asm("_binary_coproc_esp32c6_v2_13_1_bin_zz_start");
extern const uint8_t c6End[] asm("_binary_coproc_esp32c6_v2_13_1_bin_zz_end");

static bool s_dismissed = false;

void coprocVersions(char* installed, char* expected, size_t len) {
  uint32_t a = 0, b = 0, c = 0;
  hostedGetSlaveVersion(&a, &b, &c);
  snprintf(installed, len, "%u.%u.%u", (unsigned)a, (unsigned)b, (unsigned)c);
  hostedGetHostVersion(&a, &b, &c);
  snprintf(expected, len, "%u.%u.%u", (unsigned)a, (unsigned)b, (unsigned)c);
}

bool coprocOfferPending() {
  if (s_dismissed || !isAPMode() || !hostedIsInitialized()) return false;
  uint32_t a = 0, b = 0, c = 0, x = 0, y = 0, z = 0;
  hostedGetSlaveVersion(&a, &b, &c);
  hostedGetHostVersion(&x, &y, &z);
  return ESP_HOSTED_VERSION_VAL(a, b, c) < ESP_HOSTED_VERSION_VAL(x, y, z);
}

void coprocOfferDismiss() { s_dismissed = true; }

// An ESP image starts with 0xE9 and names its chip at byte 12.
static bool isC6Image(const uint8_t* p) { return p[0] == 0xE9 && p[12] == 13 && p[13] == 0; }

// Unpacks the built-in file and hands it to `sink` piece by piece. The packed
// stream ends with a checksum, so true also means the content is intact.
template <typename Sink>
static bool unpack(Sink sink) {
  std::unique_ptr<tinfl_decompressor> inf(new (std::nothrow) tinfl_decompressor);
  std::unique_ptr<uint8_t[]> dict(new (std::nothrow) uint8_t[TINFL_LZ_DICT_SIZE]);
  if (!inf || !dict) return false;
  tinfl_init(inf.get());
  const uint8_t* in = c6Start;
  size_t at = 0;
  for (;;) {
    size_t inLen = c6End - in, outLen = TINFL_LZ_DICT_SIZE - at;
    const tinfl_status st = tinfl_decompress(inf.get(), in, &inLen, dict.get(), dict.get() + at, &outLen,
                                             TINFL_FLAG_PARSE_ZLIB_HEADER);
    in += inLen;
    if (outLen && !sink(dict.get() + at, outLen)) return false;
    at = (at + outLen) & (TINFL_LZ_DICT_SIZE - 1);
    if (st == TINFL_STATUS_DONE) return true;
    if (st != TINFL_STATUS_HAS_MORE_OUTPUT) return false;
    delay(1);
  }
}

bool coprocInstall(void (*progress)(uint32_t, uint32_t), String& err) {
  if (!hostedIsInitialized()) { err = "the WiFi chip does not answer"; return false; }

  // The whole file is checked before the chip hears of it.
  uint32_t total = 0;
  bool right = false;
  const bool intact = unpack([&](uint8_t* p, size_t n) {
    if (total == 0) right = n > 16 && isC6Image(p);
    total += n;
    return right;
  });
  if (!intact) { err = right || !total ? "the built-in file is damaged" : "the built-in file is not for this WiFi chip"; return false; }
  Serial.printf("WiFi chip update: %u bytes%s\n", (unsigned)total, COPROC_DRY_RUN ? ", DRY RUN" : "");

  if (!COPROC_DRY_RUN && !hostedBeginUpdate()) { err = "the WiFi chip refused the update"; return false; }
  static const size_t CHUNK = 2048;
  uint32_t done = 0;
  const bool written = unpack([&](uint8_t* p, size_t n) {
    while (n) {
      const size_t k = std::min(n, CHUNK);
      if (COPROC_DRY_RUN) delay(20);
      else if (!hostedWriteUpdate(p, k)) return false;
      p += k;
      n -= k;
      done += k;
      progress(done, total);
      delay(1);
    }
    return true;
  });

  // The chip checks the whole image here and keeps its old one if it is not complete.
  const bool ended = COPROC_DRY_RUN || hostedEndUpdate();
  if (!written || !ended) {
    err = written ? "the WiFi chip rejected the file" : "writing to the WiFi chip failed";
    return false;
  }
  // It may restart before it answers, so a missing answer proves nothing. The
  // portal shows the installed version after the restart.
  if (!COPROC_DRY_RUN && !hostedActivateUpdate()) Serial.println("WiFi chip update: no answer to the activation");
  return true;
}

#endif // WIFI_VIA_COPROCESSOR
