#include "coproc_update.h"

#if WIFI_VIA_COPROCESSOR

#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <algorithm>
#include <memory>
#include <new>
#include "core_compat.h"

static const uint32_t STALL_MS = 15000;   // no data for this long = gone
static const uint32_t LIMIT_MS = 300000;

void coprocVersions(char* installed, char* expected, size_t len) {
  uint32_t a = 0, b = 0, c = 0;
  hostedGetSlaveVersion(&a, &b, &c);
  snprintf(installed, len, "%u.%u.%u", (unsigned)a, (unsigned)b, (unsigned)c);
  hostedGetHostVersion(&a, &b, &c);
  snprintf(expected, len, "%u.%u.%u", (unsigned)a, (unsigned)b, (unsigned)c);
}

// An ESP image starts with 0xE9 and names its chip at byte 12.
static bool isC6Image(const uint8_t* p) { return p[0] == 0xE9 && p[12] == 13 && p[13] == 0; }

bool coprocInstall(void (*progress)(uint32_t, uint32_t), String& err) {
  if (!hostedIsInitialized() || WiFi.status() != WL_CONNECTED) { err = "WiFi is not connected"; return false; }
  const String url = hostedGetUpdateURL();
  Serial.printf("WiFi chip update: %s\n", url.c_str());

  WiFiClientSecure tls;
  tls.setHandshakeTimeout(15);
  compatSetCaBundle(tls);
  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(STALL_MS);
  http.setTimeout(STALL_MS);
  const int code = http.begin(tls, url) ? http.GET() : -1;
  if (code != HTTP_CODE_OK) {
    err = code == HTTP_CODE_NOT_FOUND ? String("Espressif has no file for this version")
        : code > 0 ? "Espressif answered " + String(code) : String("Espressif not reachable");
    http.end();
    return false;
  }

  static const int CHUNK = 2048;
  const int total = http.getSize();
  WiFiClient* stream = http.getStreamPtr();
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[CHUNK]);
  if (!buf || !stream || total < CHUNK) {
    err = !buf ? "out of memory" : "unknown file size";
    http.end();
    return false;
  }

  int done = 0, have = 0;
  bool open = false;
  const uint32_t begun = millis();
  uint32_t last = begun;
  while (done < total && millis() - last < STALL_MS && millis() - begun < LIMIT_MS) {
    const int n = stream->read(buf.get() + have, std::min(total - done, CHUNK) - have);
    if (n <= 0) {
      if (!stream->connected() && !stream->available()) break;
      delay(2);
      continue;
    }
    have += n;
    last = millis();
    if (have < std::min(total - done, CHUNK)) continue;
    if (!open) {                            // the old firmware is safe up to here
      if (!isC6Image(buf.get())) { err = "the file is not for this WiFi chip"; break; }
      if (!hostedBeginUpdate()) { err = "the WiFi chip refused the update"; break; }
      open = true;
    }
    if (!hostedWriteUpdate(buf.get(), have)) { err = "writing to the WiFi chip failed"; break; }
    done += have;
    have = 0;
    progress(done, total);
    delay(1);
  }
  http.end();

  // The chip checks the whole image here and keeps its old one if it is not complete.
  const bool ended = open && hostedEndUpdate();
  if (done < total || !ended) {
    if (!err.length()) err = done < total ? "the download stopped early" : "the WiFi chip rejected the file";
    return false;
  }
  // It may restart before it answers, so a missing answer proves nothing. The
  // portal shows the installed version after the restart.
  if (!hostedActivateUpdate()) Serial.println("WiFi chip update: no answer to the activation");
  return true;
}

#endif // WIFI_VIA_COPROCESSOR
