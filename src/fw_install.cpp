#include "fw_install.h"
#include "config.h"

#ifdef ENABLE_OTA_AUTO

#include <HTTPClient.h>
#include <Update.h>
#include <WiFiClientSecure.h>
#include <mbedtls/sha256.h>
#include <algorithm>
#include <memory>
#include <new>

extern const uint8_t rootca_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");

static const uint32_t STALL_MS = 15000;   // no data for this long = gone
static const uint32_t LIMIT_MS = 600000;  // a trickle must not keep the printers offline for hours

bool fwInstallRelease(const String& tag, const String& sha256,
                      void (*progress)(uint32_t, uint32_t), String& err) {
  String url = "https://github.com/Keralots/BambuHelper/releases/download/" + tag +
               "/BambuHelper-" BOARD_VARIANT "-" + tag + "-ota.bin";
  Serial.printf("OTA auto: %s\n", url.c_str());
  Update.clearError();

  WiFiClientSecure tls;
  tls.setHandshakeTimeout(15);
  HTTPClient http;
  http.setReuse(false);
  http.setConnectTimeout(STALL_MS);
  http.setTimeout(STALL_MS);
  http.setUserAgent(CLOUD_USER_AGENT);

  // GitHub hands the file out from another host. Followed by hand: newer cores
  // drop the CA bundle when the client disconnects, so HTTPClient's own redirect
  // would fail the certificate check. It is set again for every hop.
  int code = 0;
  for (uint8_t hop = 0; hop < 4; hop++) {
    tls.setCACertBundle(rootca_crt_bundle_start);
    if (!url.startsWith("https://") || !http.begin(tls, url)) { err = "bad address"; return false; }
    code = http.GET();
    if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308) break;
    url = http.getLocation();
    http.end();
    tls.stop();
  }
  if (code != HTTP_CODE_OK) {
    char why[80] = "";
    if (code < 0) tls.lastError(why, sizeof(why));
    err = code > 0 ? "GitHub answered " + String(code) : String("GitHub not reachable ") + why;
    http.end();
    return false;
  }

  static const int CHUNK = 4096;
  const int total = http.getSize();
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[CHUNK]);
  if (!buf || total <= 0 || !Update.begin(total)) {
    err = !buf ? "out of memory" : total <= 0 ? "unknown file size" : Update.errorString();
    http.end();
    return false;
  }

  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);

  WiFiClient* stream = http.getStreamPtr();
  int done = 0;
  const uint32_t begun = millis();
  uint32_t last = begun;
  while (stream && done < total && millis() - last < STALL_MS && millis() - begun < LIMIT_MS) {
    const int n = stream->read(buf.get(), std::min(total - done, CHUNK));
    if (n <= 0) {
      if (!stream->connected() && !stream->available()) break;
      delay(2);
      continue;
    }
    if (Update.write(buf.get(), n) != (size_t)n) { err = Update.errorString(); break; }
    mbedtls_sha256_update(&sha, buf.get(), n);
    done += n;
    last = millis();
    progress(done, total);
    delay(1);   // higher priority than the loop on the same core: let it breathe
  }
  http.end();

  uint8_t hash[32];
  mbedtls_sha256_finish(&sha, hash);
  mbedtls_sha256_free(&sha);
  char hex[65];
  for (uint8_t i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", hash[i]);

  // Decided on its own, not by err being empty: a String can fail to allocate.
  const bool good = done == total && sha256.equalsIgnoreCase(hex);
  if (!good) {
    if (!err.length()) err = done < total ? "the download stopped early" : "wrong checksum";
    Update.abort();
    return false;
  }
  if (!Update.end()) {   // verifies the image and makes it the one to boot
    err = Update.errorString();
    return false;
  }
  return true;
}

#endif // ENABLE_OTA_AUTO
