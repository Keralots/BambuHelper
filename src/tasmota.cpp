#include "tasmota.h"
#include "settings.h"
#include "wifi_manager.h"
#include "bambu_mqtt.h"
#include "bambu_state.h"
#include "config.h"
#include <atomic>
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <memory>
#include <new>

#define TASMOTA_TIMEOUT_MS              1500
#define TASMOTA_TIMEOUT_FAST_MS          700
#define TASMOTA_STALE_MS               90000UL
#define TASMOTA_DEFAULT_INTERVAL_S       10
#define TASMOTA_FAILS_BEFORE_OFFLINE      3

#define PLUG_TYPE_TASMOTA                  0
#define PLUG_TYPE_SHELLY                   1
#define PLUG_TYPE_KASA                     2
#define PLUG_TYPE_SHELLY_STRIP             3

// Only the Gen4 power strip exposes a selectable outlet. Single-relay Gen2/Gen3
// plugs are always id=0, so never trust a plugOutlet left behind by a plug-type
// change, an old settings import, or a stale NVS value.
static inline uint8_t shellyOutletId(const TasmotaSettings& s) {
  return s.plugType == PLUG_TYPE_SHELLY_STRIP ? s.plugOutlet : 0;
}

// Extra outlets summed into the readings (issue #174), primary bit stripped.
// Same stale-value trap as shellyOutletId(): only the strip may carry a mask.
static inline uint8_t shellyExtraMask(const TasmotaSettings& s) {
  if (s.plugType != PLUG_TYPE_SHELLY_STRIP) return 0;
  return (uint8_t)(s.plugOutletExtra & 0x0F & ~(1u << shellyOutletId(s)));
}

#define KASA_PORT                       9999
#define KASA_MAX_COMMAND_BYTES            192
#define KASA_MAX_RESPONSE_BYTES          4096

// Auto-off temperature threshold (Celsius). Hardcoded per design ("Time +
// nozzle only"); bed temp intentionally not checked.
#define TASMOTA_AUTO_OFF_NOZZLE_MAX_C    50.0f

// Watt-triggered cloud print-start nudge. Sustained mains draw above this
// threshold means the printer is heating/moving (idle/standby is far lower).
// Auto-enabled whenever a plug maps to a CLOUD printer slot (no UI toggle).
#define TASMOTA_PRINT_START_WATTS        100.0f
#define TASMOTA_PRINT_START_SUSTAIN_MS   15000UL  // require watts high this long before nudging (filters spikes)

// #177 printer-off detection. Watt hysteresis band for plugs with no relay state
// (Tasmota): assert off below OFF, clear it only above ON. A powered-on printer
// never idles in [OFF, ON], so a real print can't false-read off.
#define TASMOTA_OFF_WATTS_ASSERT         0.5f
#define TASMOTA_OFF_WATTS_CLEAR          2.0f
// Cloud off->on: show "starting" and hold for a forced pushall to bring fresh data.
#define TASMOTA_RECONNECT_WINDOW_MS      45000UL
// A printer still sending print data is on, whatever its plug says (wrong plug mapped,
// standby under the watt threshold): data this much newer than the off reading, or this recent.
#define TASMOTA_PRINTER_ALIVE_MS         10000UL

struct TasmotaPlugRuntime {
  float    watts;
  float    todayKwh;
  float    yesterdayKwh;
  float    totalKwh;
  float    printStartTotalKwh;
  float    printUsedKwh;
  uint32_t jobKey;          // print whose baseline is in NVS (0 = not looked up yet)
  bool     mayResume;       // the print may have started before we were watching
  uint32_t lastOkMs;        // millis() of last successful poll
  uint32_t nextPollMs;
  uint8_t  failCount;
  bool     plugOffline;
  bool     kwhChanged;
  bool     powerStateKnown;  // true when the plug reports relay state directly (Shelly/Kasa)
  bool     powerOn;          // valid only when powerStateKnown
  uint32_t finishEnteredMs; // millis() when this plug's printer entered FINISH
  bool     autoOffFired;    // latch: true once Power Off has succeeded for this cycle
  uint32_t wattHighSinceMs; // millis() when watts first crossed the print-start threshold (0 = below)
  bool     wattRefreshFired;// latch: cloud refresh already nudged for the current rise
  bool     readingSaysOff;  // #177: last successful reading says the printer is off (freshness applied in the accessor)
  uint32_t plugOnEdgeMs;    // #177: millis() of the last off->on transition (0 = none)
  uint32_t plugOffEdgeMs;   // millis() of the reading that turned it off
};

static TasmotaPlugRuntime g_rt[TASMOTA_PLUG_COUNT];
static TaskHandle_t g_taskHandle = NULL;
static std::atomic<bool> g_reinit{false};   // settings changed: the task starts over

// ---------------------------------------------------------------------------
//  Persistence for last-print kWh (tsm{i}_lpk in NVS)
// ---------------------------------------------------------------------------
static void persistLastPrintKwh(uint8_t i, float v) {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, false)) return;
  char key[12]; snprintf(key, sizeof(key), "tsm%u_lpk", (unsigned)i);
  p.putFloat(key, v);
  p.end();
}

static float loadLastPrintKwh(uint8_t i) {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, true)) return -1.0f;
  char key[12]; snprintf(key, sizeof(key), "tsm%u_lpk", (unsigned)i);
  float v = p.getFloat(key, -1.0f);
  p.end();
  return v;
}

// Baseline of the running print (tsm{i}_pb): job key << 32 | float bits. One
// entry, so key and value cannot come from two different prints.
static void persistPrintBaseline(uint8_t i, uint32_t job, float kwh) {
  uint32_t bits; memcpy(&bits, &kwh, sizeof(bits));
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, false)) return;
  char key[12]; snprintf(key, sizeof(key), "tsm%u_pb", (unsigned)i);
  p.putULong64(key, ((uint64_t)job << 32) | bits);
  p.end();
}

static float loadPrintBaseline(uint8_t i, uint32_t job) {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, true)) return -1.0f;
  char key[12]; snprintf(key, sizeof(key), "tsm%u_pb", (unsigned)i);
  uint64_t v = p.getULong64(key, 0);
  p.end();
  if ((uint32_t)(v >> 32) != job) return -1.0f;
  uint32_t bits = (uint32_t)v;
  float kwh; memcpy(&kwh, &bits, sizeof(kwh));
  return kwh;
}

// ---------------------------------------------------------------------------
//  Plug <-> printer-slot mapping
// ---------------------------------------------------------------------------
uint8_t tasmotaPlugForPrinterSlot(uint8_t slot) {
#if TASMOTA_PLUG_COUNT == 1
  if (!tasmotaSettings[0].enabled) return 0xFF;
  uint8_t a = tasmotaSettings[0].assignedSlot;
  if (a == 255) return (slot == 0) ? 0 : 0xFF;       // "Any" -> canonical slot 0
  return (a == slot) ? 0 : 0xFF;
#else
  if (slot >= TASMOTA_PLUG_COUNT) return 0xFF;
  return tasmotaSettings[slot].enabled ? slot : 0xFF;
#endif
}

uint8_t tasmotaPrinterSlotForPlug(uint8_t plug) {
#if TASMOTA_PLUG_COUNT == 1
  uint8_t a = tasmotaSettings[0].assignedSlot;
  if (a != 255 && a >= MAX_ACTIVE_PRINTERS) return 0;
  return (a == 255) ? 0 : a;
#else
  return plug;
#endif
}

// "Visible" plug for a slot — LOOSE matching. Used by display helpers so the
// "Any" config still shows watts on both printer screens.
static uint8_t visiblePlugForSlot(uint8_t slot) {
#if TASMOTA_PLUG_COUNT == 1
  if (!tasmotaSettings[0].enabled) return 0xFF;
  uint8_t a = tasmotaSettings[0].assignedSlot;
  if (a == 255 || a == slot) return 0;
  return 0xFF;
#else
  if (slot >= TASMOTA_PLUG_COUNT) return 0xFF;
  return tasmotaSettings[slot].enabled ? slot : 0xFF;
#endif
}

// Public wrapper around the (static) loose mapping, for the button power-control
// feature in main.cpp. Kept here so all plug-mapping policy stays in tasmota.cpp.
uint8_t tasmotaControlPlugForSlot(uint8_t slot) {
  return visiblePlugForSlot(slot);
}

// #177: shared freshness gate for the printer-off accessors.
static inline bool plugIsFresh(uint8_t p) {
  return g_rt[p].lastOkMs != 0 && (millis() - g_rt[p].lastOkMs) < TASMOTA_STALE_MS;
}

// #177: STRICT-mapped plug is online and reports the printer powered off. STRICT
// (not the loose visibility map) so a single "Any" plug can't flag every slot.
bool tasmotaPrinterOffForSlot(uint8_t slot) {
  uint8_t p = tasmotaPlugForPrinterSlot(slot);
  if (slot >= MAX_PRINTERS || p == 0xFF || !plugIsFresh(p) || !g_rt[p].readingSaysOff) return false;
  const BambuState& s = printers[slot].state;
  // Not lastUpdate: the cloud still sends a message minutes after the power cut.
  const uint32_t data = s.lastPrintDataMs;
  if (s.connected && data != 0 &&
      ((int32_t)(data - g_rt[p].plugOffEdgeMs) > (int32_t)TASMOTA_PRINTER_ALIVE_MS ||
       (millis() - data) < TASMOTA_PRINTER_ALIVE_MS)) return false;
  return true;
}

// #177: cloud off->on "starting" window - the plug just turned on and no fresh
// print data has arrived since the edge (wrap-safe), still inside the window.
bool tasmotaPlugStartingForSlot(uint8_t slot, uint32_t lastPrintDataMs) {
  uint8_t p = tasmotaPlugForPrinterSlot(slot);
  if (p == 0xFF || !plugIsFresh(p)) return false;
  if (g_rt[p].readingSaysOff) return false;               // off again, not starting
  uint32_t edge = g_rt[p].plugOnEdgeMs;
  if (edge == 0 || (millis() - edge) >= TASMOTA_RECONNECT_WINDOW_MS) return false;
  return (int32_t)(lastPrintDataMs - edge) <= 0;           // no fresh print data since the edge
}

// ---------------------------------------------------------------------------
//  Polling + Status 10 parser
// ---------------------------------------------------------------------------
static void markPollFailure(uint8_t i) {
  if (g_rt[i].failCount < 255) g_rt[i].failCount++;
  if (g_rt[i].failCount >= TASMOTA_FAILS_BEFORE_OFFLINE) {
    g_rt[i].plugOffline = true;
  }
}

// Common post-parse update shared by all smart-plug pollers. Negative
// values mean "not reported" and leave the corresponding field untouched.
static void applyReadings(uint8_t i, float watts, float todayKwh,
                          float yestKwh, float totalKwh) {
  // Fallback: if Total is missing but Today is present, use Today as a degraded
  // same-day odometer so per-print math still works within a day.
  if (totalKwh < 0.0f && todayKwh >= 0.0f) totalKwh = todayKwh;

  g_rt[i].watts       = watts;
  g_rt[i].lastOkMs    = millis();
  g_rt[i].failCount   = 0;
  g_rt[i].plugOffline = false;

  if (todayKwh >= 0.0f && todayKwh != g_rt[i].todayKwh) {
    g_rt[i].todayKwh   = todayKwh;
    g_rt[i].kwhChanged = true;
  }
  if (yestKwh >= 0.0f)  g_rt[i].yesterdayKwh = yestKwh;
  if (totalKwh >= 0.0f) g_rt[i].totalKwh     = totalKwh;

  // #177: derive on/off from the just-applied reading (relay state and watts are
  // both settled by the caller at this point). Freshness is NOT stored here - the
  // accessor applies it, so a stuck "off" expires when polls stop.
  bool wasOff = g_rt[i].readingSaysOff;
  bool newOff = g_rt[i].powerStateKnown
              ? !g_rt[i].powerOn                                  // relay: clean bool
              : wasOff ? (watts < TASMOTA_OFF_WATTS_CLEAR)        // hysteresis: stay off until a clear rise
                       : (watts < TASMOTA_OFF_WATTS_ASSERT);      // else assert off below the low threshold
  if (wasOff && !newOff) {
    g_rt[i].plugOnEdgeMs = millis();
    // Cloud printer just powered on: force a pushall so the display leaves the
    // stale / "starting" state in seconds instead of waiting for the 5-min idle
    // push. Cloud + configured only; runs on the poll task, so defer to MQTT.
    uint8_t slot = tasmotaPrinterSlotForPlug(i);
    if (slot < MAX_ACTIVE_PRINTERS && isPrinterConfigured(slot) &&
        isCloudMode(printers[slot].config.mode)) {
      requestCloudRefreshFromTask(slot);
    }
  }
  if (!wasOff && newOff) g_rt[i].plugOffEdgeMs = millis();
  g_rt[i].readingSaysOff = newOff;
}

// Tasmota: GET /cm?cmnd=Status 10 -> StatusSNS.ENERGY {Power, Today, Yesterday, Total}
static void pollTasmota(uint8_t i) {
  TasmotaSettings& s = tasmotaSettings[i];

  char url[64];
  snprintf(url, sizeof(url), "http://%s/cm?cmnd=Status%%2010", s.ip);

  HTTPClient http;
  http.setTimeout(g_rt[i].plugOffline ? TASMOTA_TIMEOUT_FAST_MS : TASMOTA_TIMEOUT_MS);
  if (!http.begin(url)) {
    Serial.printf("[Tasmota %u] begin failed: %s\n", i, url);
    markPollFailure(i);
    return;
  }

  int code = http.GET();
  if (code != 200) {
    Serial.printf("[Tasmota %u] HTTP %d from %s\n", i, code, s.ip);
    http.end();
    markPollFailure(i);
    return;
  }

  String body = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    Serial.printf("[Tasmota %u] JSON parse error: %s\n", i, err.c_str());
    markPollFailure(i);
    return;
  }

  JsonVariant energy = doc["StatusSNS"]["ENERGY"];
  if (energy.isNull()) energy = doc["ENERGY"];
  if (energy.isNull()) {
    Serial.printf("[Tasmota %u] ENERGY object missing in response\n", i);
    markPollFailure(i);
    return;
  }

  JsonVariant power     = energy["Power"];
  JsonVariant today     = energy["Today"];
  JsonVariant yesterday = energy["Yesterday"];
  JsonVariant total     = energy["Total"];

  if (power.isNull()) {
    Serial.printf("[Tasmota %u] Power field missing\n", i);
    markPollFailure(i);
    return;
  }

  float newWatts = power.as<float>();
  float newToday = today.isNull()     ? -1.0f : today.as<float>();
  float newYest  = yesterday.isNull() ? -1.0f : yesterday.as<float>();
  float newTotal = total.isNull()     ? -1.0f : total.as<float>();

  // Tasmota's Status 10 has no relay state — keep the watt-inference fallback
  // for the on/off buttons.
  g_rt[i].powerStateKnown = false;
  applyReadings(i, newWatts, newToday, newYest, newTotal);

  Serial.printf("[Tasmota %u] Power=%.0fW Today=%.3fkWh Total=%.3fkWh\n",
                i, newWatts, newToday, newTotal);
}

// Shelly Gen2/Gen3/Gen4 (same RPC API): GET /rpc/Switch.GetStatus?id=N -> {apower (W),
// aenergy.total (Wh), output (bool)}. Single-relay plugs (Gen2/3) are always id=0;
// the Gen4 power strip exposes multiple outlets (id=0-3), selected by the po param.
// Issue #115 reporter used /rpc/Shelly.GetStatus -> "switch:0".apower
// and /relay/0?turn=on|off; the Switch RPC is the narrower equivalent.
// Shelly reports no Today/Yesterday odometer, so those stay at their -1 sentinel.
// aenergy.total is a cumulative Wh counter (can be reset) — divide by 1000 for kWh.
static void pollShelly(uint8_t i, uint8_t po) {
  TasmotaSettings& s = tasmotaSettings[i];

  char url[64];
  snprintf(url, sizeof(url), "http://%s/rpc/Switch.GetStatus?id=%u", s.ip, po);

  HTTPClient http;
  http.setTimeout(g_rt[i].plugOffline ? TASMOTA_TIMEOUT_FAST_MS : TASMOTA_TIMEOUT_MS);
  if (!http.begin(url)) {
    Serial.printf("[Shelly %u] begin failed: %s\n", i, url);
    markPollFailure(i);
    return;
  }

  int code = http.GET();
  if (code != 200) {
    if (code == 401) {
      Serial.printf("[Shelly %u] HTTP 401 — password-protected Shelly not supported "
                    "(digest auth unavailable)\n", i);
    } else {
      Serial.printf("[Shelly %u] HTTP %d from %s\n", i, code, s.ip);
    }
    http.end();
    markPollFailure(i);
    return;
  }

  String body = http.getString();
  http.end();

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  if (err) {
    Serial.printf("[Shelly %u] JSON parse error: %s\n", i, err.c_str());
    markPollFailure(i);
    return;
  }

  JsonVariant apower = doc["apower"];
  if (apower.isNull()) {
    Serial.printf("[Shelly %u] apower field missing\n", i);
    markPollFailure(i);
    return;
  }

  float newWatts = apower.as<float>();
  JsonVariant aetotal = doc["aenergy"]["total"];          // Wh
  float newTotal = aetotal.isNull() ? -1.0f : (aetotal.as<float>() / 1000.0f);

  JsonVariant output = doc["output"];
  g_rt[i].powerStateKnown = !output.isNull();
  g_rt[i].powerOn         = output.as<bool>();

  // Shelly has no Today/Yesterday — pass -1 so those stay unavailable.
  applyReadings(i, newWatts, -1.0f, -1.0f, newTotal);

  Serial.printf("[Shelly %u] outlet=%u Power=%.0fW Total=%.3fkWh Output=%d\n",
                i, po, newWatts, newTotal, g_rt[i].powerOn ? 1 : 0);
}

// Gen4 strip with extra outlets (#174): one Shelly.GetStatus covers all four
// switches, so summing costs one request. `mask` includes the primary bit;
// relay state and control stay on the primary, only the numbers aggregate.
static void pollShellyStripSum(uint8_t i, uint8_t mask) {
  TasmotaSettings& s = tasmotaSettings[i];
  const uint8_t primary = shellyOutletId(s);

  char url[64];
  snprintf(url, sizeof(url), "http://%s/rpc/Shelly.GetStatus", s.ip);

  HTTPClient http;
  http.setTimeout(g_rt[i].plugOffline ? TASMOTA_TIMEOUT_FAST_MS : TASMOTA_TIMEOUT_MS);
  if (!http.begin(url)) {
    Serial.printf("[Shelly %u] begin failed: %s\n", i, url);
    markPollFailure(i);
    return;
  }

  int code = http.GET();
  if (code != 200) {
    if (code == 401) {
      Serial.printf("[Shelly %u] HTTP 401 — password-protected Shelly not supported "
                    "(digest auth unavailable)\n", i);
    } else {
      Serial.printf("[Shelly %u] HTTP %d from %s\n", i, code, s.ip);
    }
    http.end();
    markPollFailure(i);
    return;
  }

  String body = http.getString();
  http.end();

  JsonDocument filter;
  for (uint8_t o = 0; o < 4; o++) {
    if (!(mask & (1u << o))) continue;
    char key[12];
    snprintf(key, sizeof(key), "switch:%u", o);
    filter[key]["apower"]           = true;
    filter[key]["aenergy"]["total"] = true;
    filter[key]["output"]           = true;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body, DeserializationOption::Filter(filter));
  if (err) {
    Serial.printf("[Shelly %u] JSON parse error: %s\n", i, err.c_str());
    markPollFailure(i);
    return;
  }

  float    watts     = 0.0f;
  float    totalWh   = 0.0f;
  bool     sawWatts  = false;
  bool     sawEnergy = false;
  uint8_t  counted   = 0;

  for (uint8_t o = 0; o < 4; o++) {
    if (!(mask & (1u << o))) continue;
    char key[12];
    snprintf(key, sizeof(key), "switch:%u", o);
    JsonVariant sw = doc[key];
    if (sw.isNull()) {
      // Configured outlet the strip doesn't expose (mis-set mask): skip, don't fail.
      Serial.printf("[Shelly %u] outlet %u absent from Shelly.GetStatus\n", i, o);
      continue;
    }
    JsonVariant apower = sw["apower"];
    if (!apower.isNull()) { watts += apower.as<float>(); sawWatts = true; }
    JsonVariant aetotal = sw["aenergy"]["total"];          // Wh
    if (!aetotal.isNull()) { totalWh += aetotal.as<float>(); sawEnergy = true; }
    counted++;
  }

  if (!sawWatts) {
    Serial.printf("[Shelly %u] no apower in Shelly.GetStatus\n", i);
    markPollFailure(i);
    return;
  }

  // Relay state = primary outlet only; that is what Switch.Set drives.
  char primaryKey[12];
  snprintf(primaryKey, sizeof(primaryKey), "switch:%u", primary);
  JsonVariant output = doc[primaryKey]["output"];
  g_rt[i].powerStateKnown = !output.isNull();
  g_rt[i].powerOn         = output.as<bool>();

  applyReadings(i, watts, -1.0f, -1.0f, sawEnergy ? (totalWh / 1000.0f) : -1.0f);

  Serial.printf("[Shelly %u] mask=0x%X (%u outlets) Power=%.0fW Total=%.3fkWh Output=%d\n",
                i, mask, counted, watts, totalWh / 1000.0f, g_rt[i].powerOn ? 1 : 0);
}

// TP-Link Kasa legacy local protocol (KP115/HS110 family): TCP port 9999,
// 4-byte big-endian payload length, then autokey-XOR encrypted JSON.
static bool kasaReadExact(WiFiClient& client, uint8_t* dst, size_t len,
                          uint32_t deadline) {
  size_t received = 0;
  while (received < len && (int32_t)(deadline - millis()) > 0) {
    int available = client.available();
    if (available > 0) {
      size_t wanted = len - received;
      if ((size_t)available < wanted) wanted = (size_t)available;
      int n = client.read(dst + received, wanted);
      if (n > 0) {
        received += (size_t)n;
        continue;
      }
    }
    if (!client.connected() && client.available() == 0) break;
    vTaskDelay(pdMS_TO_TICKS(1));
  }
  return received == len;
}

static bool kasaRequest(const char* host, const char* command, JsonDocument& doc,
                        uint32_t timeoutMs) {
  size_t commandLen = strlen(command);
  if (commandLen == 0 || commandLen > KASA_MAX_COMMAND_BYTES) return false;

  // One shared deadline bounds connect + both reads by timeoutMs total, not 3x
  // it. (A setTimeout(timeoutMs) here was a dead no-op: WiFiClient::setTimeout
  // takes seconds, and connect() below overwrites the timeout regardless.)
  uint32_t deadline = millis() + timeoutMs;
  WiFiClient client;
  if (!client.connect(host, KASA_PORT, (int32_t)timeoutMs)) return false;

  uint8_t header[4] = {
    (uint8_t)(commandLen >> 24), (uint8_t)(commandLen >> 16),
    (uint8_t)(commandLen >> 8),  (uint8_t)commandLen
  };
  if (client.write(header, sizeof(header)) != sizeof(header)) {
    client.stop();
    return false;
  }

  uint8_t encrypted[KASA_MAX_COMMAND_BYTES];
  uint8_t key = 0xAB;
  for (size_t n = 0; n < commandLen; ++n) {
    encrypted[n] = key ^ (uint8_t)command[n];
    key = encrypted[n];
  }
  if (client.write(encrypted, commandLen) != commandLen) {
    client.stop();
    return false;
  }

  if (!kasaReadExact(client, header, sizeof(header), deadline)) {
    client.stop();
    return false;
  }
  uint32_t responseLen = ((uint32_t)header[0] << 24) |
                         ((uint32_t)header[1] << 16) |
                         ((uint32_t)header[2] << 8)  |
                         (uint32_t)header[3];
  if (responseLen == 0 || responseLen > KASA_MAX_RESPONSE_BYTES) {
    client.stop();
    return false;
  }

  std::unique_ptr<uint8_t[]> response(new (std::nothrow) uint8_t[responseLen + 1]);
  if (!response || !kasaReadExact(client, response.get(), responseLen, deadline)) {
    client.stop();
    return false;
  }
  client.stop();

  key = 0xAB;
  for (uint32_t n = 0; n < responseLen; ++n) {
    uint8_t cipher = response[n];
    response[n] = key ^ cipher;
    key = cipher;
  }
  response[responseLen] = '\0';

  DeserializationError err = deserializeJson(doc, response.get(), responseLen);
  if (err) {
    Serial.printf("[Kasa] JSON parse error: %s\n", err.c_str());
    return false;
  }
  return true;
}

static float kasaReading(JsonVariantConst values, const char* regularKey,
                         const char* milliKey) {
  JsonVariantConst regular = values[regularKey];
  if (!regular.isNull()) return regular.as<float>();
  JsonVariantConst milli = values[milliKey];
  if (!milli.isNull()) return milli.as<float>() / 1000.0f;
  return -1.0f;
}

static void pollKasa(uint8_t i) {
  TasmotaSettings& s = tasmotaSettings[i];
  JsonDocument doc;
  uint32_t timeout = g_rt[i].plugOffline ? TASMOTA_TIMEOUT_FAST_MS : TASMOTA_TIMEOUT_MS;
  if (!kasaRequest(s.ip,
      "{\"system\":{\"get_sysinfo\":{}},\"emeter\":{\"get_realtime\":{}}}",
      doc, timeout)) {
    Serial.printf("[Kasa %u] No response from %s:%u\n", i, s.ip, KASA_PORT);
    markPollFailure(i);
    return;
  }

  JsonVariantConst system = doc["system"]["get_sysinfo"];
  JsonVariantConst emeter = doc["emeter"]["get_realtime"];
  if (system.isNull() || emeter.isNull() ||
      system["err_code"].as<int>() != 0 || emeter["err_code"].as<int>() != 0) {
    Serial.printf("[Kasa %u] Status or energy object missing/error\n", i);
    markPollFailure(i);
    return;
  }

  float newWatts = kasaReading(emeter, "power", "power_mw");
  float newTotal = kasaReading(emeter, "total", "total_wh");
  if (newWatts < 0.0f) {
    Serial.printf("[Kasa %u] Power field missing\n", i);
    markPollFailure(i);
    return;
  }

  g_rt[i].powerStateKnown = !system["relay_state"].isNull();
  g_rt[i].powerOn         = system["relay_state"].as<int>() != 0;
  // The local realtime endpoint provides a cumulative total, not Today/Yesterday.
  applyReadings(i, newWatts, -1.0f, -1.0f, newTotal);

  Serial.printf("[Kasa %u] Power=%.0fW Total=%.3fkWh Output=%d\n",
                i, newWatts, newTotal, g_rt[i].powerOn ? 1 : 0);
}

static void pollOne(uint8_t i) {
  TasmotaSettings& s = tasmotaSettings[i];
  if (!s.enabled || s.ip[0] == '\0') return;
  uint8_t extra = shellyExtraMask(s);
  if (extra) pollShellyStripSum(i, (uint8_t)((1u << shellyOutletId(s)) | extra));
  else if (s.plugType == PLUG_TYPE_SHELLY || s.plugType == PLUG_TYPE_SHELLY_STRIP) pollShelly(i, shellyOutletId(s));
  else if (s.plugType == PLUG_TYPE_KASA) pollKasa(i);
  else                                   pollTasmota(i);
}

// ---------------------------------------------------------------------------
//  Auto power-off
// ---------------------------------------------------------------------------
static bool sendPowerCommand(uint8_t i, bool on) {
  TasmotaSettings& s = tasmotaSettings[i];
  if (s.ip[0] == '\0') return false;

  const char* tag = (s.plugType == PLUG_TYPE_SHELLY || s.plugType == PLUG_TYPE_SHELLY_STRIP) ? "Shelly" :
                    (s.plugType == PLUG_TYPE_KASA ? "Kasa" : "Tasmota");
  if (s.plugType == PLUG_TYPE_KASA) {
    char command[80];
    snprintf(command, sizeof(command),
             "{\"system\":{\"set_relay_state\":{\"state\":%u}}}", on ? 1 : 0);
    JsonDocument doc;
    if (!kasaRequest(s.ip, command, doc, TASMOTA_TIMEOUT_MS)) {
      Serial.printf("[Kasa %u] Power %s request failed\n", i, on ? "On" : "Off");
      return false;
    }
    int error = doc["system"]["set_relay_state"]["err_code"] | -1;
    if (error == 0) {
      g_rt[i].powerStateKnown = true;
      g_rt[i].powerOn = on;
      Serial.printf("[Kasa %u] Power %s sent successfully\n", i, on ? "On" : "Off");
      return true;
    }
    Serial.printf("[Kasa %u] Power %s error %d\n", i, on ? "On" : "Off", error);
    return false;
  }

  char url[64];
  if (s.plugType == PLUG_TYPE_SHELLY || s.plugType == PLUG_TYPE_SHELLY_STRIP) {
    // Shelly Gen2: GET /rpc/Switch.Set?id=0&on=true|false (issue #115 Gen1
    // equivalent was /relay/0?turn=on|off). The Gen4 power strip uses the same
    // RPC with a user-selected outlet id.
    snprintf(url, sizeof(url), "http://%s/rpc/Switch.Set?id=%u&on=%s", s.ip, shellyOutletId(s), on ? "true" : "false");
  } else {
    snprintf(url, sizeof(url), "http://%s/cm?cmnd=Power%%20%s", s.ip, on ? "On" : "Off");
  }

  HTTPClient http;
  http.setTimeout(TASMOTA_TIMEOUT_MS);
  if (!http.begin(url)) return false;
  int code = http.GET();
  http.end();

  if (code == 200) {
    Serial.printf("[%s %u] Power %s sent successfully\n", tag, i, on ? "On" : "Off");
    return true;
  }
  Serial.printf("[%s %u] Power %s HTTP %d\n", tag, i, on ? "On" : "Off", code);
  return false;
}

static bool sendPowerOff(uint8_t i) { return sendPowerCommand(i, false); }

bool tasmotaSetPower(uint8_t plug, bool on) {
  if (plug >= TASMOTA_PLUG_COUNT) return false;
  if (!tasmotaSettings[plug].enabled) return false;
  bool ok = sendPowerCommand(plug, on);
  if (ok) {
    // Force a fresh poll soon so stats reflect the new state.
    g_rt[plug].nextPollMs = millis() + 500;
  }
  return ok;
}

static void evaluateAutoOff(uint8_t i) {
  TasmotaSettings& s = tasmotaSettings[i];
  if (!s.enabled) return;

  uint8_t slot = tasmotaPrinterSlotForPlug(i);
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  if (!isPrinterConfigured(slot)) return;

  BambuState& ps = printers[slot].state;
  uint32_t now = millis();

  bool mqttFresh = ps.connected
                && ps.lastPrintDataMs > 0
                && (now - ps.lastPrintDataMs) < BAMBU_STALE_TIMEOUT;

  if (ps.gcodeStateId == GCODE_FINISH && mqttFresh) {
    if (g_rt[i].finishEnteredMs == 0) {
      g_rt[i].finishEnteredMs = now;
      Serial.printf("[Power %u] FINISH detected on slot %u, auto-off timer armed\n", i, slot);
    }
    // Door-open cancel: user is at the printer, abort this auto-off cycle.
    // Latch via autoOffFired so we don't re-evaluate; new print resets both.
    if (s.autoOffEnabled
        && s.autoOffCancelOnDoor
        && !g_rt[i].autoOffFired
        && ps.doorSensorPresent
        && ps.doorOpen) {
      Serial.printf("[Power %u] Auto-off cancelled: door opened on slot %u\n", i, slot);
      g_rt[i].autoOffFired = true;
    }
    // Calibration cancel: Bambu Studio still needs the printer after a
    // calibration print to read back / save results (issue #149), so never
    // power it off automatically.
    if (s.autoOffEnabled
        && !g_rt[i].autoOffFired
        && isCalibrationPrint(ps)) {
      Serial.printf("[Tasmota %u] Auto-off skipped: calibration print on slot %u\n", i, slot);
      g_rt[i].autoOffFired = true;
    }
    uint32_t elapsedMin = (now - g_rt[i].finishEnteredMs) / 60000UL;
    if (s.autoOffEnabled
        && !g_rt[i].autoOffFired
        && elapsedMin >= s.autoOffDelayMin
        && ps.nozzleTemp > 0.0f
        && ps.nozzleTemp < TASMOTA_AUTO_OFF_NOZZLE_MAX_C
        && !ps.ams.anyDrying
        && !g_rt[i].plugOffline
        && g_rt[i].lastOkMs > 0) {
      Serial.printf("[Power %u] Auto-off conditions met (elapsed=%u min, nozzle=%.1fC)\n",
                    i, (unsigned)elapsedMin, ps.nozzleTemp);
      if (sendPowerOff(i)) {
        g_rt[i].autoOffFired = true;
      }
    }
  } else if (isPrintingGcodeState(ps.gcodeStateId)) {
    // New print -> reset timer and latch
    if (g_rt[i].finishEnteredMs != 0 || g_rt[i].autoOffFired) {
      Serial.printf("[Power %u] New print detected on slot %u, auto-off reset\n", i, slot);
    }
    g_rt[i].finishEnteredMs = 0;
    g_rt[i].autoOffFired = false;
  }
  // else (!mqttFresh or other states): hold finishEnteredMs as-is, do not fire
}

// ---------------------------------------------------------------------------
//  Watt-triggered cloud print-start nudge (auto when a plug maps to a cloud
//  printer). The Bambu cloud broker sometimes drops the IDLE->RUNNING state
//  delta to a subscriber, so the device sits on the clock during a live print
//  until a manual Handy refresh. A sustained mains-power rise is a
//  hardware-truthful "printer just started" signal — fire one pushall to pull
//  fresh state. Cloud + non-printing only: LAN already polls fast and an active
//  print already streams. Runs on the Tasmota task, so it defers the publish to
//  the MQTT task via requestCloudRefreshFromTask().
// ---------------------------------------------------------------------------
static void maybeWattTriggerRefresh(uint8_t i) {
  uint8_t slot = tasmotaPrinterSlotForPlug(i);
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  if (!isPrinterConfigured(slot)) return;
  if (!isCloudMode(printers[slot].config.mode)) return;

  BambuState& ps = printers[slot].state;
  if (ps.printing) {                  // already printing: nothing to detect, re-arm
    g_rt[i].wattHighSinceMs = 0;
    g_rt[i].wattRefreshFired = false;
    return;
  }

  float w = g_rt[i].watts;
  if (g_rt[i].plugOffline || w < 0.0f) return;   // no trustworthy reading yet

  if (w < TASMOTA_PRINT_START_WATTS) {           // below threshold: re-arm
    g_rt[i].wattHighSinceMs = 0;
    g_rt[i].wattRefreshFired = false;
    return;
  }

  uint32_t now = millis();
  if (g_rt[i].wattHighSinceMs == 0) g_rt[i].wattHighSinceMs = now;
  if (!g_rt[i].wattRefreshFired &&
      (now - g_rt[i].wattHighSinceMs) >= TASMOTA_PRINT_START_SUSTAIN_MS) {
    Serial.printf("[Power %u] %.0fW sustained -> cloud print-start nudge (slot %u)\n",
                  i, w, slot);
    requestCloudRefreshFromTask(slot);
    g_rt[i].wattRefreshFired = true;
  }
}

static void resetRuntime() {
  for (uint8_t i = 0; i < TASMOTA_PLUG_COUNT; ++i) {
    g_rt[i] = {};
    // Explicit "no data yet" sentinels. Zero would look like valid 0 W / 0 kWh
    // readings before the first poll, and could let an early markEnd() persist
    // a bogus 0-kWh print.
    g_rt[i].watts              = -1.0f;
    g_rt[i].todayKwh           = -1.0f;
    g_rt[i].yesterdayKwh       = -1.0f;
    g_rt[i].totalKwh           = -1.0f;
    g_rt[i].printStartTotalKwh = -1.0f;
    g_rt[i].mayResume          = true;
    g_rt[i].printUsedKwh       = loadLastPrintKwh(i);   // -1.0f if never recorded
    g_rt[i].lastOkMs           = 0;
    g_rt[i].nextPollMs         = 0;
  }
}

// ---------------------------------------------------------------------------
//  FreeRTOS task — per-plug scheduling
// ---------------------------------------------------------------------------
static void pollTask(void*) {
  for (;;) {
    if (g_reinit.exchange(false)) resetRuntime();   // drops a reading taken with the old settings
    if (!isWiFiConnected()) {
      vTaskDelay(pdMS_TO_TICKS(2000));
      continue;
    }
    uint32_t now = millis();
    uint32_t earliestNext = now + 30000;
    bool anyEnabled = false;
    for (uint8_t i = 0; i < TASMOTA_PLUG_COUNT; ++i) {
      if (!tasmotaSettings[i].enabled) continue;
      anyEnabled = true;
      if ((int32_t)(now - g_rt[i].nextPollMs) >= 0) {
        pollOne(i);
        if (g_reinit) break;
        evaluateAutoOff(i);
        maybeWattTriggerRefresh(i);
        uint8_t pi = tasmotaSettings[i].pollInterval;
        if (pi < 10) pi = 10;
        if (pi > 60) pi = 60;
        g_rt[i].nextPollMs = millis() + (uint32_t)pi * 1000UL;
      }
      if ((int32_t)(g_rt[i].nextPollMs - earliestNext) < 0) {
        earliestNext = g_rt[i].nextPollMs;
      }
    }
    if (g_reinit) continue;
    if (!anyEnabled) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
      continue;
    }
    int32_t sleepMs = (int32_t)(earliestNext - millis());
    if (sleepMs < 200) sleepMs = 200;
    if (sleepMs > 30000) sleepMs = 30000;
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(sleepMs));
  }
}

// ---------------------------------------------------------------------------
//  Lifecycle
// ---------------------------------------------------------------------------
void tasmotaInit() {
  resetRuntime();
  if (g_taskHandle != NULL) {
    // Never delete the task: it may be inside a network call.
    g_reinit = true;
    xTaskNotifyGive(g_taskHandle);
    return;
  }

  bool anyEnabled = false;
  for (uint8_t i = 0; i < TASMOTA_PLUG_COUNT; ++i) {
    if (tasmotaSettings[i].enabled && tasmotaSettings[i].ip[0] != '\0') {
      anyEnabled = true; break;
    }
  }
  if (anyEnabled) {
    xTaskCreate(pollTask, "tasmota", 6144, NULL, 1, &g_taskHandle);
  }
}

// ---------------------------------------------------------------------------
//  Print start/end marks (per-plug)
// ---------------------------------------------------------------------------
void tasmotaMarkPrintStart(uint8_t i, bool mayResume) {
  if (i >= TASMOTA_PLUG_COUNT) return;
  if (!tasmotaSettings[i].enabled) return;
  g_rt[i].jobKey    = 0;
  g_rt[i].mayResume = mayResume;
  if (g_rt[i].totalKwh < 0.0f) {
    // No successful poll yet — refuse to baseline. markEnd will see start<0
    // and skip persisting a bogus 0-kWh print.
    g_rt[i].printStartTotalKwh = -1.0f;
    g_rt[i].printUsedKwh = -1.0f;
    Serial.printf("[Power %u] Print start: no poll yet, baseline unknown\n", i);
    return;
  }
  g_rt[i].printStartTotalKwh = g_rt[i].totalKwh;
  g_rt[i].printUsedKwh = -1.0f;
  Serial.printf("[Power %u] Print start marked, Total=%.3fkWh\n", i, g_rt[i].totalKwh);
}

static uint32_t hashStr(uint32_t h, const char* s) {
  do { h = (h ^ (uint8_t)*s) * 16777619UL; } while (*s++);
  return h;
}

void tasmotaTrackPrint(uint8_t i, const char* taskId, const char* name) {
  if (i >= TASMOTA_PLUG_COUNT || !tasmotaSettings[i].enabled) return;
  TasmotaPlugRuntime& rt = g_rt[i];
  // The plug is part of the key: another plug has another odometer.
  uint32_t job = hashStr(2166136261UL, tasmotaSettings[i].ip);
  job = (job ^ tasmotaSettings[i].plugOutlet) * 16777619UL;
  job = (job ^ tasmotaSettings[i].plugOutletExtra) * 16777619UL;
  job = hashStr(hashStr(job, taskId), name);
  if (job == 0) job = 1;
  if (job == rt.jobKey) return;
  rt.jobKey = job;

  if (rt.mayResume) {
    rt.mayResume = false;
    float base = loadPrintBaseline(i, job);
    if (base >= 0.0f && (rt.totalKwh < 0.0f || base <= rt.totalKwh)) {
      rt.printStartTotalKwh = base;
      rt.printUsedKwh = -1.0f;
      Serial.printf("[Power %u] Print resumed, start Total=%.3fkWh\n", i, base);
      return;
    }
  }
  if (rt.printStartTotalKwh >= 0.0f) persistPrintBaseline(i, job, rt.printStartTotalKwh);
}

void tasmotaMarkPrintEnd(uint8_t i) {
  if (i >= TASMOTA_PLUG_COUNT) return;
  if (!tasmotaSettings[i].enabled) return;
  float start = g_rt[i].printStartTotalKwh;
  float total = g_rt[i].totalKwh;
  if (start < 0.0f || total < 0.0f) {
    Serial.printf("[Power %u] Print end: no baseline, keeping previous lpk\n", i);
    return;
  }
  if (total >= start) {
    g_rt[i].printUsedKwh = total - start;
    g_rt[i].kwhChanged   = true;
    persistLastPrintKwh(i, g_rt[i].printUsedKwh);
    Serial.printf("[Power %u] Print end marked, used=%.3fkWh\n", i, g_rt[i].printUsedKwh);
  }
}

// ---------------------------------------------------------------------------
//  Display-side accessors (slot-keyed)
// ---------------------------------------------------------------------------
bool tasmotaIsActiveForSlot(uint8_t slot) {
  uint8_t p = visiblePlugForSlot(slot);
  if (p == 0xFF) return false;
  if (g_rt[p].lastOkMs == 0) return false;
  return (millis() - g_rt[p].lastOkMs) < TASMOTA_STALE_MS;
}

bool tasmotaConfiguredForSlot(uint8_t slot) {
  return visiblePlugForSlot(slot) != 0xFF;
}

float tasmotaGetWattsForSlot(uint8_t slot) {
  uint8_t p = visiblePlugForSlot(slot);
  if (p == 0xFF || g_rt[p].lastOkMs == 0) return 0.0f;
  return g_rt[p].watts;
}

uint8_t tasmotaDisplayModeForSlot(uint8_t slot) {
  uint8_t p = visiblePlugForSlot(slot);
  if (p == 0xFF) return 0;
  return tasmotaSettings[p].displayMode;
}

float tasmotaGetPrintKwhUsedForSlot(uint8_t slot) {
  uint8_t p = tasmotaPlugForPrinterSlot(slot);  // STRICT
  if (p == 0xFF) return -1.0f;
  return g_rt[p].printUsedKwh;
}

float tasmotaTariffForSlot(uint8_t /*slot*/) {
  // Tariff is global (one electricity provider, one rate). Slot parameter
  // kept for callsite compatibility but no longer routes through the plug
  // mapping — the kWh check upstream already gates whether cost is drawn.
  return tasmotaTariffPerKwh;
}

const char* tasmotaCurrencySymbol() {
  return tasmotaCurrency;
}

bool tasmotaKwhChangedForSlot(uint8_t slot) {
  uint8_t p = tasmotaPlugForPrinterSlot(slot);  // STRICT
  if (p == 0xFF) return false;
  if (!g_rt[p].kwhChanged) return false;
  g_rt[p].kwhChanged = false;
  return true;
}

void tasmotaGetStats(uint8_t plug, TasmotaPlugStatsView* out) {
  if (!out) return;
  if (plug >= TASMOTA_PLUG_COUNT) {
    out->online = false;
    out->watts = -1.0f;
    out->todayKwh = -1.0f;
    out->totalKwh = -1.0f;
    out->printUsedKwh = -1.0f;
    out->powerStateKnown = false;
    out->powerOn = false;
    return;
  }
  bool online = tasmotaSettings[plug].enabled
             && g_rt[plug].lastOkMs > 0
             && (millis() - g_rt[plug].lastOkMs) < TASMOTA_STALE_MS;
  out->online          = online;
  out->watts           = g_rt[plug].watts;
  out->todayKwh        = g_rt[plug].todayKwh;
  out->totalKwh        = g_rt[plug].totalKwh;
  out->printUsedKwh    = g_rt[plug].printUsedKwh;
  out->powerStateKnown = online && g_rt[plug].powerStateKnown;
  out->powerOn         = g_rt[plug].powerOn;
}
