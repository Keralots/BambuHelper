#include "bambu_mqtt.h"
#include "bambu_state.h"
#include "settings.h"
#include "display_ui.h"
#include "config.h"
#include "bambu_cloud.h"
#include "cloud_login.h"
#include "hms_lookup.h"    // hmsIsDescribed: undescribed HMS codes never enter state

#include <ArduinoJson.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <algorithm>
#include <esp_task_wdt.h>

// Built-in CA certificate bundle for cloud TLS verification
#include "core_compat.h"

class MqttRxClient;

// ── Per-connection context ──────────────────────────────────────────────────
struct MqttConn {
  uint8_t slotIndex;
  WiFiClientSecure* tls;
  MqttRxClient* io;          // PubSubClient's view of tls (non-blocking receive)
  PubSubClient* mqtt;
  MqttDiag diag;
  unsigned long lastReconnectAttempt;
  unsigned long lastPushallRequest;
  uint32_t pushallSeqId;
  unsigned long connectTime;
  bool initialPushallSent;
  bool gotDataSinceConnect;  // true after first message on current connection
  bool active;           // connection slot in use
  uint16_t consecutiveFails;  // for exponential backoff
  uint8_t authRefusals;       // cloud: CONNACK 4/5 in a row, i.e. a dead token
  unsigned long retryDelayMs; // cloud: wait before the next attempt, drawn once per failure
  bool yielded;               // a live session we closed ourselves, see mqttMakeRoom()
  bool printerUnreachable;    // LAN TCP probe failed: printer off, probe on a flat interval
  unsigned long disconnectSince;  // grace period before showing "connecting" screen
  bool wasConnected;              // track connected->disconnected transitions for logging
  unsigned long stalePushallSentMs;  // when recovery pushall was sent on stale detection
  unsigned long lastRecoveryResolvedMs;  // when last recovery resolved (cooldown timer)
  bool hotFinishArmed;       // FINISH cycle observed cold targets at least once
  bool hotFinishHintConsumed;// FINISH-hot recovery pushall already sent this cycle
#if HAS_HMS_UI
  // HMS baseline window. Codes reported while open are the printer's standing
  // complaints, not news. The window runs from connect until, and including,
  // the first report that arrives after the pushall carrying the full snapshot
  // was published — there is no snapshot-vs-delta marker on the wire, so a
  // delta landing between that publish and its reply is a known, accepted race.
  bool hmsBaselineOpen;
  bool hmsBaselineSeal;      // the baseline pushall is out: next report closes
#endif
};

static MqttConn conns[MAX_ACTIVE_PRINTERS];

// Serials and account ids in logs people post publicly: "31B..0514 (15)" is
// enough to spot a wrong or cut one. Loop task only.
static const char* logId(const char* id) {
  static char buf[2][24];
  static uint8_t turn = 0;
  char* out = buf[turn ^= 1];
  const size_t n = strlen(id);
  if (n > 8) snprintf(out, sizeof(buf[0]), "%.3s..%s (%u)", id, id + n - 4, (unsigned)n);
  else       snprintf(out, sizeof(buf[0]), "(%u)", (unsigned)n);
  return out;
}

bool mqttDebugLog = false;

static void mqttCallback(char* topic, byte* payload, unsigned int length);

static bool isP2SSerial(const char* serial) {
  return serial && strncmp(serial, "22E", 3) == 0;
}

// H2S "093": single nozzle, so the extruder.info dual-nozzle detection misses it.
static bool isH2SSerial(const char* serial) {
  return serial && strncmp(serial, "093", 3) == 0;
}

// H3C "32X": single extruder, door in stat bit 23 (seen on fw 01.01.03.00).
static bool isH3CSerial(const char* serial) {
  return serial && strncmp(serial, "32X", 3) == 0;
}

// H2D "094", H2D Pro "239", H2C "31B", X2D "20P". Not the H3C / P3C: one extruder
// that swaps hotends.
bool isDualNozzleSerial(const char* serial) {
  if (!serial) return false;
  return strncmp(serial, "094", 3) == 0 || strncmp(serial, "239", 3) == 0 ||
         strncmp(serial, "31B", 3) == 0 || strncmp(serial, "20P", 3) == 0;
}

// P1P/P1S/A1/A1 mini/A2L have no chamber sensor; they still send a placeholder
// chamber_temper (5 on a live P1S), so it is gated by model, not value.
bool hasChamberSensor(const char* serial) {
  if (!serial || strlen(serial) < 3) return true;
  return !(strncmp(serial, "01P", 3) == 0 || strncmp(serial, "01S", 3) == 0 ||
           strncmp(serial, "039", 3) == 0 || strncmp(serial, "030", 3) == 0 ||
           strncmp(serial, "26A", 3) == 0);
}

// Printers that report the door sensor in home_flag bit 23 (per Bambu Lab wiki
// + ha-bambulab convention): X1C "00M", X1 "00W", X1E "03W".
// H2 series, P2S and H3C use "stat" instead; P1/A1 have no door sensor.
static bool usesHomeFlagDoorSensor(const char* serial) {
  if (!serial) return false;
  return strncmp(serial, "00M", 3) == 0 ||   // X1C
         strncmp(serial, "00W", 3) == 0 ||   // X1
         strncmp(serial, "03W", 3) == 0;     // X1E
}

static bool usesStatDoorSensor(bool dualNozzle, const char* serial) {
  return dualNozzle || isP2SSerial(serial) || isH2SSerial(serial) || isH3CSerial(serial);
}


// Conditional debug print
#define MQTT_LOG(fmt, ...) do { if (mqttDebugLog) Serial.printf("MQTT: " fmt "\n", ##__VA_ARGS__); } while(0)

// Top-level print fields copied out of a packet too big for the buffer.
static const char* const kSvKeys[] = {
  "gcode_state", "mc_percent", "mc_remaining_time", "layer_num", "total_layer_num", "stg_cur" };
static constexpr size_t kSvN = sizeof(kSvKeys) / sizeof(kSvKeys[0]);
static constexpr size_t kCarry = 40;   // > longest "key":value, so none splits unseen
static bool s_rxSalvaged = false;      // the callback is handling a salvaged report

// Non-blocking MQTT receive. PubSubClient reads a whole packet in one blocking
// call, and an H2 pushes ~38 KB of full status every ~2 s that trickles in over
// 0.3-1 s - the main loop (display, LED, web) froze for that long each time.
// This layer assembles packets from whatever bytes are already there, hands a
// finished PUBLISH straight to the callback, and passes only the small control
// packets (CONNACK, SUBACK, PINGRESP) through to PubSubClient.
class MqttRxClient : public Client {
 public:
  typedef void (*Handler)(char* topic, byte* payload, unsigned int length);
  explicit MqttRxClient(WiFiClientSecure& t) : _t(t) {}
  ~MqttRxClient() { free(_pkt); }

  // Incoming packet buffer (PubSubClient keeps only a small one for sending).
  bool begin(size_t cap, Handler h) {
    _h = h;
    if (_pkt && _cap == cap) return true;
    free(_pkt);
    _pkt = (uint8_t*)malloc(cap);
    _cap = _pkt ? cap : 0;
    return _pkt != nullptr;
  }

  int connect(IPAddress ip, uint16_t port) override { reset(); return _t.connect(ip, port); }
  int connect(const char* host, uint16_t port) override { reset(); return _t.connect(host, port); }
  size_t write(uint8_t b) override { return _t.write(b); }
  size_t write(const uint8_t* b, size_t n) override { return _t.write(b, n); }
  int available() override { pump(); return (int)(_passLen - _passPos); }
  int read() override {
    if (_passPos >= _passLen) pump();
    return _passPos < _passLen ? _pass[_passPos++] : -1;
  }
  int read(uint8_t* b, size_t n) override {
    size_t got = 0;
    while (got < n) { const int c = read(); if (c < 0) break; b[got++] = (uint8_t)c; }
    return got ? (int)got : -1;
  }
  int peek() override {
    if (_passPos >= _passLen) pump();
    return _passPos < _passLen ? _pass[_passPos] : -1;
  }
  void flush() override { _t.flush(); }
  void stop() override { reset(); _t.stop(); }
  // Drops any partial packet. PubSubClient::connect() reuses a still-open TLS
  // socket without calling connect() here, so callers reset before it.
  void reset() { _hdrLen = 0; _inBody = _skip = false; _passPos = _passLen = 0; }
  uint8_t connected() override { return _t.connected(); }
  operator bool() override { return (bool)_t; }

 private:
  // Pull in whatever is already readable; never waits for more. At most one
  // PUBLISH per call - the rest waits for the next loop pass.
  void pump() {
    if (!_pkt || _pumping) return;
    _pumping = true;
    _delivered = false;
    pumpBody();
    _pumping = false;
  }
  void pumpBody() {
    while (_passPos >= _passLen && !_delivered) {   // let PubSubClient drain a control packet first
      const int a = _t.available();
      if (a <= 0) return;
      if (!_inBody) {
        const int c = _t.read();
        if (c < 0) return;
        _hdr[_hdrLen++] = (uint8_t)c;
        if (_hdrLen == 1) { _rem = 0; _mult = 1; continue; }
        _rem += (uint32_t)(c & 0x7F) * _mult;
        _mult *= 128;
        if (c & 0x80) {
          if (_hdrLen >= 5) { stop(); return; }   // malformed length: framing is lost
          continue;
        }
        _inBody = true;
        _got = 0;
        const bool publish = (_hdr[0] >> 4) == 3;
        if (publish && ((_hdr[0] >> 1) & 3) == 3) { stop(); return; }   // QoS 3 is invalid
        _skip = _rem > (publish ? _cap : sizeof(_pass) - _hdrLen);
        if (_skip) { _carry = 0; _tlen = 0; memset(_sv, 0, sizeof(_sv)); }
        if (_rem == 0) finish();
        continue;
      }
      size_t n = std::min<size_t>((size_t)a, _rem - _got);
      if (_skip) {
        // _pkt is idle while a too-big packet drains: scan it for core fields.
        n = std::min(n, _cap - _carry);
        const int r = _t.read(_pkt + _carry, n);
        if (r <= 0) return;
        scanSkipped((size_t)r);
        _got += (uint32_t)r;
      } else {
        const int r = _t.read(_pkt + _got, n);
        if (r <= 0) return;
        _got += (uint32_t)r;
      }
      if (_got >= _rem) finish();
    }
  }

  // Oversize salvage: a pushall past the buffer (H3C 18.5 KB on a 16 KB dual-
  // printer CYD) is dropped, but its state/progress fields are copied out on the
  // way so the slot does not sit in UNKNOWN.
  void scanSkipped(size_t r) {
    const uint8_t* fresh = _pkt + _carry;
    // Body starts with the 2-byte topic length and the topic.
    for (size_t i = 0; i < r && _got + i < 2 + sizeof(_topic) - 1; i++) {
      const uint32_t o = _got + i;
      if (o == 0)      _tlen = (uint16_t)(fresh[i] << 8);
      else if (o == 1) _tlen |= fresh[i];
      else if (o - 2 < _tlen) _topic[o - 2] = (char)fresh[i];
    }
    const size_t len = _carry + r;
    const char* b = (const char*)_pkt;
    for (size_t i = 0; i < len; i++) {
      if (b[i] != '"') continue;
      for (size_t k = 0; k < kSvN; k++) {
        const size_t kl = strlen(kSvKeys[k]);
        size_t p = i + 1 + kl;
        if (p + 1 >= len || b[p] != '"' || memcmp(b + i + 1, kSvKeys[k], kl) != 0) continue;
        p++;
        while (p < len && b[p] == ' ') p++;
        if (p >= len || b[p] != ':') break;
        p++;
        while (p < len && b[p] == ' ') p++;
        size_t e = p;
        while (e < len && e - p < sizeof(_sv[0]) &&
               (isalnum((unsigned char)b[e]) || b[e] == '"' || b[e] == '-' || b[e] == '.' || b[e] == '_')) e++;
        // Only a terminated value counts; a cut one comes round again in the carry.
        if (e < len && e > p && e - p < sizeof(_sv[0]) && (b[e] == ',' || b[e] == '}')) {
          memcpy(_sv[k], b + p, e - p);
          _sv[k][e - p] = '\0';
        }
        break;
      }
    }
    _carry = std::min(len, kCarry);
    memmove(_pkt, _pkt + len - _carry, _carry);
  }

  // Hands the salvaged fields to the callback as a small report. Returns how many.
  size_t deliverSalvage() {
    if ((_hdr[0] >> 4) != 3 || _tlen == 0 || _tlen >= sizeof(_topic)) return 0;
    _topic[_tlen] = '\0';
    size_t n = 0, cnt = 0;
    char* out = (char*)_pkt;
    n += snprintf(out, _cap, "{\"print\":{");
    for (size_t k = 0; k < kSvN; k++) {
      if (!_sv[k][0]) continue;
      n += snprintf(out + n, _cap - n, "%s\"%s\":%s", cnt ? "," : "", kSvKeys[k], _sv[k]);
      cnt++;
    }
    n += snprintf(out + n, _cap - n, "}}");
    if (!cnt || !_h) return 0;
    _delivered = true;
    s_rxSalvaged = true;
    _h(_topic, _pkt, (unsigned int)n);
    s_rxSalvaged = false;
    return cnt;
  }

  void finish() {
    if (_skip) {
      const size_t got = deliverSalvage();
      MQTT_LOG("RX: dropped a %u B packet (buffer %u B), salvaged %u field(s)",
               (unsigned)_rem, (unsigned)_cap, (unsigned)got);
    } else if ((_hdr[0] >> 4) == 3) {            // PUBLISH
      // No PUBACK is sent: we subscribe at QoS 0, so the broker never sends QoS 1+.
      _delivered = true;
      const uint8_t qos = (_hdr[0] >> 1) & 3;
      const uint16_t tl = _rem >= 2 ? (uint16_t)((_pkt[0] << 8) | _pkt[1]) : 0;
      const uint32_t start = 2u + tl + (qos ? 2u : 0u);
      if (_h && tl > 0 && start <= _rem) {
        char topic[128];
        const size_t n = std::min<size_t>(tl, sizeof(topic) - 1);
        memcpy(topic, _pkt + 2, n);
        topic[n] = '\0';
        _h(topic, _pkt + start, (unsigned int)(_rem - start));
      }
    } else {                                     // control packet: replay to PubSubClient
      memcpy(_pass, _hdr, _hdrLen);
      memcpy(_pass + _hdrLen, _pkt, _rem);
      _passPos = 0;
      _passLen = _hdrLen + _rem;
    }
    _hdrLen = 0;
    _inBody = false;
    _skip = false;
  }


  WiFiClientSecure& _t;
  Handler  _h = nullptr;
  uint8_t* _pkt = nullptr;
  size_t   _cap = 0;
  uint8_t  _hdr[5];
  uint8_t  _hdrLen = 0;
  bool     _inBody = false, _skip = false, _pumping = false, _delivered = false;
  uint32_t _rem = 0, _mult = 1, _got = 0;
  uint8_t  _pass[64];
  size_t   _passPos = 0, _passLen = 0;
  char     _topic[48];                  // oversize salvage: "device/<serial>/report"
  uint16_t _tlen = 0;
  size_t   _carry = 0;
  char     _sv[kSvN][12];               // raw JSON value per kSvKeys entry, "" = not seen
};


// ---------------------------------------------------------------------------
const char* mqttRcToString(int rc) {
  switch (rc) {
    case -10: return "Out of memory";
    case -4: return "Timeout";
    case -3: return "Lost connection";
    case -2: return "Connect failed";
    case -1: return "Disconnected";
    case  0: return "Connected";
    case  1: return "Bad protocol";
    case  2: return "Bad client ID";
    case  3: return "Unavailable";
    case  4: return "Bad credentials";
    case  5: return "Unauthorized";
    default: return "Unknown";
  }
}

const MqttDiag& getMqttDiag(uint8_t slot) {
  if (slot >= MAX_ACTIVE_PRINTERS) slot = 0;
  conns[slot].diag.freeHeap = ESP.getFreeHeap();
  return conns[slot].diag;
}

const char* pushallReasonToString(uint8_t reason) {
  switch ((PushallReason)reason) {
    case PUSHALL_INITIAL:            return "Initial";
    case PUSHALL_RETRY_NO_DATA:      return "Retry (No Data)";
    case PUSHALL_PERIODIC:           return "Periodic";
    case PUSHALL_RECOVERY_PRINT:     return "Recovery (Print)";
    case PUSHALL_RECOVERY_CONN_DEAD: return "Recovery (Conn Dead)";
    case PUSHALL_RECOVERY_FINISH:    return "Recovery (Finish)";
    case PUSHALL_RECOVERY_IDLE:      return "Recovery (Idle)";
    case PUSHALL_RECOVERY_IDLE_HOT:  return "Recovery (Idle/Hot)";
    case PUSHALL_RECOVERY_FINISH_HOT:return "Recovery (Finish/Hot)";
    case PUSHALL_RECOVERY_FAILED:    return "Recovery (Failed)";
    case PUSHALL_MANUAL:             return "Manual";
    case PUSHALL_PERIODIC_IDLE:      return "Periodic (Idle)";
    case PUSHALL_NONE:
    default:                         return "Never";
  }
}

// ---------------------------------------------------------------------------
//  Free TLS + MQTT client memory for one connection
// ---------------------------------------------------------------------------
static void releaseClients(MqttConn& c) {
  if (c.mqtt) { delete c.mqtt; c.mqtt = nullptr; }
  if (c.io)   { delete c.io;   c.io   = nullptr; }
  if (c.tls)  { delete c.tls;  c.tls  = nullptr; }
}

// ---------------------------------------------------------------------------
//  Lazy allocation of TLS + MQTT clients for one connection
// ---------------------------------------------------------------------------
static bool ensureClients(MqttConn& c) {
  if (c.tls && c.mqtt) return true;

  uint32_t freeHeap = ESP.getFreeHeap();
  MQTT_LOG("[%d] ensureClients() heap=%u min=%u", c.slotIndex, freeHeap, BAMBU_MIN_FREE_HEAP);
  if (freeHeap < BAMBU_MIN_FREE_HEAP) {
    MQTT_LOG("[%d] NOT ENOUGH HEAP!", c.slotIndex);
    return false;
  }

  if (!c.tls) {
    c.tls = new (std::nothrow) WiFiClientSecure();
    if (!c.tls) {
      MQTT_LOG("[%d] Failed to allocate WiFiClientSecure!", c.slotIndex);
      return false;
    }
    MQTT_LOG("[%d] WiFiClientSecure allocated OK", c.slotIndex);
  }
  if (isCloudMode(printers[c.slotIndex].config.mode)) {
    // Cloud: use built-in CA certificate bundle for proper TLS verification
    compatSetCaBundle(*c.tls);
    c.tls->setTimeout(15);
  } else {
    // LAN: printers use self-signed certs, skip verification
    c.tls->setInsecure();
    c.tls->setTimeout(5);
  }

  if (!c.io) {
    c.io = new (std::nothrow) MqttRxClient(*c.tls);
    if (!c.io) {
      MQTT_LOG("[%d] Failed to allocate the MQTT receive layer!", c.slotIndex);
      delete c.tls;
      c.tls = nullptr;
      return false;
    }
  }
  if (!c.mqtt) {
    c.mqtt = new (std::nothrow) PubSubClient(*c.io);
    if (!c.mqtt) {
      MQTT_LOG("[%d] Failed to allocate PubSubClient!", c.slotIndex);
      delete c.io;
      c.io = nullptr;
      delete c.tls;
      c.tls = nullptr;
      return false;
    }
    MQTT_LOG("[%d] PubSubClient allocated OK", c.slotIndex);
  }

  PrinterConfig& cfg = printers[c.slotIndex].config;
  if (isCloudMode(cfg.mode)) {
    const char* broker = getBambuBroker(cfg.region);
    MQTT_LOG("[%d] setServer(%s, %d) [CLOUD]", c.slotIndex, broker, BAMBU_PORT);
    c.mqtt->setServer(broker, BAMBU_PORT);
  } else {
    MQTT_LOG("[%d] setServer(%s, %d) [LOCAL]", c.slotIndex, cfg.ip, BAMBU_PORT);
    c.mqtt->setServer(cfg.ip, BAMBU_PORT);
  }
  // Reduce MQTT buffer when LOW_RAM user opts into experimental 2-printer mode -
  // 40 KB per slot leaves no headroom for the second TLS handshake on CYD/C3.
  // 16 KB is enough for typical P1/A1 pushall (~5-15 KB); X1/H2 with full AMS
  // payload may be truncated, which is part of the "experimental" trade-off.
  size_t bufSize = BAMBU_BUFFER_SIZE;
#ifdef BOARD_LOW_RAM
  if (dualPrinterUnsafe) bufSize = 16384;
#endif
  // Incoming packets land in the receive layer; PubSubClient's own buffer only
  // builds outgoing packets. The largest is CONNECT: ~1.3 KB with the cloud token
  // (< 1200 B), under 100 B on LAN; commands stay under 256 B.
  const size_t txSize = isCloudMode(cfg.mode) ? 1536 : 512;
  if (!c.io->begin(bufSize, mqttCallback) || !c.mqtt->setBufferSize(txSize)) {
    MQTT_LOG("[%d] MQTT buffers (%u) FAILED — not enough heap!", c.slotIndex, (unsigned)bufSize);
    delete c.mqtt; c.mqtt = nullptr;
    delete c.io;   c.io   = nullptr;
    delete c.tls;  c.tls  = nullptr;
    return false;
  }
  c.mqtt->setCallback(mqttCallback);
  c.mqtt->setKeepAlive(isCloudMode(cfg.mode) ? BAMBU_CLOUD_KEEPALIVE : BAMBU_KEEPALIVE);

  return true;
}

// ---------------------------------------------------------------------------
//  Request pushall for one connection
// ---------------------------------------------------------------------------
static bool requestPushall(MqttConn& c, PushallReason reason) {
  if (!c.mqtt) return false;

  PrinterConfig& cfg = printers[c.slotIndex].config;
  char topic[64];
  snprintf(topic, sizeof(topic), "device/%s/request", cfg.serial);

  char payload[128];
  snprintf(payload, sizeof(payload),
           "{\"pushing\":{\"sequence_id\":\"%u\",\"command\":\"pushall\","
           "\"version\":1,\"push_target\":1}}",
           c.pushallSeqId++);

  MQTT_LOG("[%d] pushall (%s) -> %s", c.slotIndex, pushallReasonToString(reason), logId(cfg.serial));
  if (!c.mqtt->publish(topic, payload)) {
    MQTT_LOG("[%d] pushall publish FAILED", c.slotIndex);
    return false;
  }
  c.lastPushallRequest = millis();
  c.diag.pushallTotal++;
  switch (reason) {
    case PUSHALL_RECOVERY_PRINT:     c.diag.recoveryPrint++;    break;
    case PUSHALL_RECOVERY_CONN_DEAD: c.diag.recoveryConnDead++; break;
    case PUSHALL_RECOVERY_FINISH:    c.diag.recoveryFinish++;   break;
    case PUSHALL_RECOVERY_IDLE:      c.diag.recoveryIdle++;     break;
    case PUSHALL_RECOVERY_IDLE_HOT:  c.diag.recoveryIdleHot++;  break;
    case PUSHALL_RECOVERY_FINISH_HOT:c.diag.recoveryFinishHot++;break;
    case PUSHALL_RECOVERY_FAILED:    c.diag.recoveryFailed++;   break;
    default: break;
  }
  c.diag.lastPushallMs = c.lastPushallRequest;
  c.diag.lastPushallReason = (uint8_t)reason;
  return true;
}

// ---------------------------------------------------------------------------
//  Chamber light control: publish a ledctrl command (LAN + Cloud, same topic)
// ---------------------------------------------------------------------------
static bool sendLightCtrlNode(MqttConn& c, const char* topic, const char* node, bool on) {
  char payload[192];
  snprintf(payload, sizeof(payload),
           "{\"system\":{\"sequence_id\":\"%u\",\"command\":\"ledctrl\","
           "\"led_node\":\"%s\",\"led_mode\":\"%s\","
           "\"led_on_time\":500,\"led_off_time\":500,"
           "\"loop_times\":0,\"interval_time\":0}}",
           c.pushallSeqId++, node, on ? "on" : "off");
  if (!c.mqtt->publish(topic, payload)) {
    MQTT_LOG("[%d] ledctrl %s publish FAILED", c.slotIndex, node);
    return false;
  }
  return true;
}

static bool sendLightCtrl(MqttConn& c, bool on) {
  if (!c.mqtt) return false;

  PrinterConfig& cfg = printers[c.slotIndex].config;
  char topic[64];
  snprintf(topic, sizeof(topic), "device/%s/request", cfg.serial);

  MQTT_LOG("[%d] light %s -> %s", c.slotIndex, on ? "on" : "off", logId(cfg.serial));
  bool ok = sendLightCtrlNode(c, topic, "chamber_light", on);
  // H2C/H2D have a second bar (chamber_light2) the app keeps in sync; control both.
  if (printers[c.slotIndex].state.hasSecondLight)
    ok &= sendLightCtrlNode(c, topic, "chamber_light2", on);
  // Stamped even if the publish failed - the printer may still refuse it (#185).
  // 0 means "never", so step off it.
  unsigned long now = millis();
  printers[c.slotIndex].state.ctrlCmdSentMs = now ? now : 1;
  return ok;
}

static void clearLiveMetrics(BambuState& s) {
  s.nozzleTemp = 0;    s.nozzleTarget = 0;
  s.nozzleTempN[0] = 0; s.nozzleTargetN[0] = 0;
  s.nozzleTempN[1] = 0; s.nozzleTargetN[1] = 0;
  s.bedTemp = 0;       s.bedTarget = 0;
  s.chamberTemp = 0;
  s.progress = 0;
  s.remainingMinutes = 0;
  s.layerNum = 0;      s.totalLayers = 0;
  s.coolingFanPct = 0; s.auxFanPct = 0; s.auxFanRightPct = 0;
  s.chamberFanPct = 0; s.exhaustFanPct = 0; s.heatbreakFanPct = 0;
  s.fanGearSeen = false;
  s.airductFuncs = 0;
  s.speedLevel = 0;
  s.wifiSignal = 0;
  s.doorOpen = false;  s.doorSensorPresent = false;
  s.subtaskName[0] = '\0';
  // Clear AMS drying state so stale drying doesn't block screen sleep
  s.ams.anyDrying = false;
  for (uint8_t i = 0; i < AMS_MAX_UNITS; i++)
    s.ams.units[i].dryRemainMin = 0;
#if HAS_HMS_UI
  // The printer is gone; a live error badge must not outlive it. The baseline
  // set deliberately survives - those codes will still be standing when the
  // printer comes back, and the re-baseline window extends it if they changed.
  s.printError = 0;
  s.printErrorSeen = false;
  s.hmsCount = 0;
  s.hmsTotal = 0;
  s.hmsSuppressed = 0;
  s.hmsOverflow = false;
  s.hmsWorstSeverity = 0;
  s.hmsOwnCmdRejected = false;
#endif
}

// ---------------------------------------------------------------------------
//  Find which MqttConn owns a given serial (for callback routing)
// ---------------------------------------------------------------------------
static MqttConn* findConnBySerial(const char* serial, size_t serialLen) {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!conns[i].active) continue;
    PrinterConfig& cfg = printers[conns[i].slotIndex].config;
    if (strlen(cfg.serial) == serialLen &&
        strncmp(cfg.serial, serial, serialLen) == 0) {
      return &conns[i];
    }
  }
  return nullptr;
}

// Fill one AmsTray from a tray JSON object (full-snapshot fields).
// logIdx is only used for the color debug log.
static void parseTrayFields(JsonObject tray, AmsTray& t, uint8_t logIdx) {
  if (tray["tray_type"].is<const char*>()) {
    t.present = true;
    const char* colorStr = nullptr;
    if (tray["tray_color"].is<const char*>())
      colorStr = tray["tray_color"].as<const char*>();
    // Fallback to cols[0] when tray_color is missing or too short.
    // A1 AMS Lite is reported to populate cols even when tray_color
    // is absent on some firmware revisions.
    if ((!colorStr || strlen(colorStr) < 6) &&
        tray["cols"].is<JsonArray>() &&
        tray["cols"].size() > 0 &&
        tray["cols"][0].is<const char*>()) {
      colorStr = tray["cols"][0].as<const char*>();
    }
    if (colorStr) {
      t.colorRgb565 = bambuColorToRgb565(colorStr);
      MQTT_LOG("AMS tray %d color: \"%s\" -> 0x%04X", logIdx, colorStr, t.colorRgb565);
    }
    const char* name = nullptr;
    if (tray["tray_sub_brands"].is<const char*>() &&
        strlen(tray["tray_sub_brands"].as<const char*>()) > 0)
      name = tray["tray_sub_brands"].as<const char*>();
    else
      name = tray["tray_type"].as<const char*>();
    if (name) strlcpy(t.type, name, sizeof(t.type));
    int8_t rawRemain = tray["remain"].is<int>() ? (int8_t)tray["remain"].as<int>() : -1;
    // Treat remain=0 as "unknown" so the bar renders in the
    // filament color instead of pure track color. Many models
    // report 0 even on loaded RFID spools - X1C has no AMS
    // weight sensor so remain stays 0 indefinitely, and A1 AMS
    // Lite reports 0 on uncalibrated/third-party spools.
    // A truly empty spool would have triggered a filament-out
    // halt long before this matters cosmetically.
    if (rawRemain == 0) rawRemain = -1;
    t.remain = rawRemain;
    // tray_weight is a string ("1000"); "0" on spools without RFID data.
    int w = tray["tray_weight"].is<const char*>() ? atoi(tray["tray_weight"].as<const char*>())
          : tray["tray_weight"].is<int>() ? tray["tray_weight"].as<int>() : 0;
    t.weightG = (w > 0 && w < 10000) ? (uint16_t)w : 0;
  } else {
    t.present = false;
    t.type[0] = '\0';
    t.weightG = 0;
  }
}

// Map raw (unitId, trayInUnit) to sequential flat index.
// Raw unit ids may be non-sequential (e.g. 128 for AMS HT).
static uint8_t normalizeTrayIndex(const AmsState& ams,
                                  uint8_t rawUnitId, uint8_t trayInUnit) {
  // Only the first AMS_TRAY_UNITS units own tray slots. A match past that has
  // unit-level data but no trays[] entry, so it must fall through to the
  // overflow capture rather than index off the end of the array.
  for (uint8_t i = 0; i < ams.unitCount && i < AMS_TRAY_UNITS; i++) {
    const AmsUnit& u = ams.units[i];
    if (u.id == rawUnitId && trayInUnit >= u.trayBase &&
        trayInUnit - u.trayBase < AMS_TRAYS_PER_UNIT)
      return i * AMS_TRAYS_PER_UNIT + (trayInUnit - u.trayBase);
  }
  // Fallback: AMS2 compat (rawId 0-3 == seqIdx)
  if (rawUnitId < AMS_TRAY_UNITS && trayInUnit < AMS_TRAYS_PER_UNIT)
    return rawUnitId * AMS_TRAYS_PER_UNIT + trayInUnit;
  return 255;
}

static bool amsHasSplitUnit(const AmsState& a) {
  for (uint8_t i = 0; i < a.unitCount && i < AMS_MAX_UNITS; i++)
    if (amsUnitIsSplit(a, i)) return true;
  return false;
}

// units[] entries one raw unit takes: one per four trays, never fewer than it had
// (a partial update may list only some of its trays, or none).
static uint8_t amsTrayGroups(JsonObject unit, uint8_t uid, const AmsUnit* prev) {
  uint8_t groups = 1;
  for (JsonObject tray : unit["tray"].as<JsonArray>()) {
    if (!tray["id"].is<const char*>()) continue;
    const int tid = atoi(tray["id"].as<const char*>());
    if (tid >= 0 && tid < 3 * AMS_TRAYS_PER_UNIT && tid / AMS_TRAYS_PER_UNIT + 1 > groups)
      groups = tid / AMS_TRAYS_PER_UNIT + 1;
  }
  uint8_t had = 0;
  for (uint8_t i = 0; i < AMS_MAX_UNITS; i++)
    if (prev[i].present && prev[i].id == uid) had++;
  return had > groups ? had : groups;
}

// hours = what was set on the printer, 0 = not reported: then the longest time
// seen stands in for it.
static void amsSetDryTime(AmsUnit& u, uint16_t dt, int hours) {
  if (dt > 0 && hours > 0 && hours <= 99 && hours * 60 >= dt) u.dryTotalMin = hours * 60;
  else if (dt > 0 && (u.dryRemainMin == 0 || dt > u.dryTotalMin)) u.dryTotalMin = dt;
  if (dt == 0) u.dryTotalMin = 0;
  u.dryRemainMin = dt;
}

// Humidity / temperature fields, on a unit or on one of its zones.
static void amsSetReadings(AmsUnit& u, JsonObject src) {
  if (src["humidity"].is<const char*>())
    u.humidity = atoi(src["humidity"].as<const char*>());
  if (src["humidity_raw"].is<const char*>())
    u.humidityRaw = atoi(src["humidity_raw"].as<const char*>());
  if (src["temp"].is<const char*>())
    u.temp = atof(src["temp"].as<const char*>());
}

// Zoned unit (AMS 3H): readings sit in zone_info[]. Each group shows the zone that
// holds most of its slots (a tie goes to the lower id). Returns the drying timer of
// zone 0, the heated one, or -1; zone 1 repeats it, sometimes stale.
static int amsApplyZones(AmsUnit* g, uint8_t groups, JsonArray zones) {
  int dry = -1;
  uint8_t best[AMS_MAX_UNITS] = {0};
  const bool complete = zones.size() >= 2;   // a lone zone says nothing about the others
  for (JsonObject z : zones) {
    const int zid = z["zone_id"] | -1;
    if (zid < 0 || zid >= AMS_ZONE_NONE) continue;
    uint16_t slots = 0;
    for (int slot : z["zone_slots"].as<JsonArray>())
      if (slot >= 0 && slot < 16) slots |= 1u << slot;
    for (uint8_t i = 0; i < groups; i++) {
      if (!complete && g[i].zone != AMS_ZONE_NONE) continue;
      const uint8_t n = __builtin_popcount((slots >> g[i].trayBase) & 0x0F);
      if (n > best[i] || (n > 0 && n == best[i] && zid < g[i].zone)) {
        best[i] = n;
        g[i].zone = zid;
      }
    }
#if HAS_UI_LVGL
    if (zid == 0 && slots) g[0].dryMask = slots;
#endif
    if (zid == 0) dry = z["dry_time"] | -1;
  }
  for (JsonObject z : zones) {
    const int zid = z["zone_id"] | -1;
    for (uint8_t i = 0; i < groups; i++)
      if (g[i].zone == zid) amsSetReadings(g[i], z);
  }
  return dry;
}

#if HAS_HMS_UI
// ---------------------------------------------------------------------------
//  HMS list maintenance
// ---------------------------------------------------------------------------

// Record a code as standing. Only called inside the connect baseline window:
// whatever the printer is already complaining about when we arrive is its
// normal state, not news, and must never light the badge or fire an alert.
static void hmsAddBaseline(BambuState& s, uint32_t attr, uint32_t code) {
  if (s.hmsBaselineSaturated) return;
  for (uint8_t i = 0; i < s.hmsBaselineCount; i++)
    if (s.hmsBaseline[i].attr == attr && s.hmsBaseline[i].code == code) return;

  if (s.hmsBaselineCount < HMS_BASELINE_MAX) {
    s.hmsBaseline[s.hmsBaselineCount].attr = attr;
    s.hmsBaseline[s.hmsBaselineCount].code = code;
    s.hmsBaselineCount++;
    return;
  }

  // Full: evict a severity-3-or-unknown member to make room. Those never alert
  // under the default severity setting, so losing their baseline status is the
  // cheapest thing we can give up.
  for (uint8_t i = 0; i < s.hmsBaselineCount; i++) {
    if (hmsSeverityRank(s.hmsBaseline[i].code) >= 2) {
      s.hmsBaseline[i].attr = attr;
      s.hmsBaseline[i].code = code;
      return;
    }
  }

  // Nothing cheap left to drop. See BambuState.hmsBaselineSaturated.
  s.hmsBaselineSaturated = true;
  Serial.printf("MQTT: HMS baseline saturated (>%d standing codes) — "
                "treating all codes on this connection as baseline\n",
                HMS_BASELINE_MAX);
}

// Insert into the kept subset, held sorted by (severity rank, key). Sorting by
// content rather than arrival order means a printer reshuffling its array does
// not read as a change, and hms[0] is always the worst entry.
static void hmsInsertSorted(BambuState& s, uint32_t attr, uint32_t code) {
  uint8_t  rank = hmsSeverityRank(code);
  uint64_t key  = hmsKeyOf(attr, code);

  uint8_t pos = 0;
  while (pos < s.hmsCount) {
    uint8_t otherRank = hmsSeverityRank(s.hms[pos].code);
    if (rank < otherRank) break;
    if (rank == otherRank && key < hmsKeyOf(s.hms[pos].attr, s.hms[pos].code)) break;
    pos++;
  }
  if (pos >= HMS_MAX_ENTRIES) return;  // ranks below everything we already keep

  uint8_t last = (s.hmsCount < HMS_MAX_ENTRIES) ? s.hmsCount
                                                : (uint8_t)(HMS_MAX_ENTRIES - 1);
  for (uint8_t i = last; i > pos; i--) s.hms[i] = s.hms[i - 1];
  s.hms[pos].attr = attr;
  s.hms[pos].code = code;
  if (s.hmsCount < HMS_MAX_ENTRIES) s.hmsCount++;
}
#endif  // HAS_HMS_UI

// ---------------------------------------------------------------------------
//  Parse MQTT payload into a BambuState (extracted for routing)
// ---------------------------------------------------------------------------
// baselineWindow: this report still counts as "what was already wrong when we
// connected" — see the MqttConn.hmsBaseline* flags.
static void parseMqttPayload(byte* payload, unsigned int length, BambuState& s,
                             const char* serial, bool baselineWindow) {
  const char* payloadEnd = (const char*)payload + length;
#if !HAS_HMS_UI
  (void)baselineWindow;
#endif

  // Filter document to reduce parse memory
  JsonDocument filter;
  JsonObject pf = filter["print"].to<JsonObject>();
  pf["gcode_state"] = true;
  pf["stg_cur"] = true;     // current stage (changing filament, leveling...) while RUNNING
  pf["mc_percent"] = true;
  pf["mc_remaining_time"] = true;
  pf["nozzle_temper"] = true;
  pf["nozzle_target_temper"] = true;
  pf["bed_temper"] = true;
  pf["bed_target_temper"] = true;
  pf["chamber_temper"] = true;
  pf["ctc"]["info"]["temp"] = true;           // legacy/alternate chamber temp path
  pf["device"]["ctc"]["info"]["temp"] = true; // H2C/H2D chamber temp path
  pf["subtask_name"] = true;
  pf["mapping"] = true;
  pf["task_id"] = true;     // cloud job id - plate thumbnail lookup
  pf["plate_idx"] = true;     // slicer filament -> AMS tray map of the current job
  pf["print_type"] = true;  // "system" = device-initiated calibration (issue #149)
  pf["gcode_file"] = true;  // built-in calibration gcode names (issue #149)
  pf["layer_num"] = true;
  pf["total_layer_num"] = true;
  pf["cooling_fan_speed"] = true;
  pf["big_fan1_speed"] = true;
  pf["big_fan2_speed"] = true;
  pf["heatbreak_fan_speed"] = true;
  pf["fan_gear"] = true;   // packed PWM 0-255 per fan (byte0=part, byte1=aux, byte2=chamber)
  pf["wifi_signal"] = true;
  pf["spd_lvl"] = true;
  pf["stat"] = true;       // H2/P2S door sensor (hex string, bit 0x00800000 = door open)
  pf["home_flag"] = true;  // X1 series door sensor (int, bit 23 = door open)
  pf["lights_report"][0]["node"] = true;  // chamber_light on/off/flashing state
  pf["lights_report"][0]["mode"] = true;
#if HAS_HMS_UI
  pf["print_error"] = true;             // single uint32, 0 = no error
  pf["hms"][0]["attr"] = true;          // array-of-object form, as lights_report above
  pf["hms"][0]["code"] = true;          // ts_boot/ts_unix deliberately not kept:
                                        // they change on every report and would
                                        // make the array look different each time
#endif
  // Note: H2D/H2C extruder data is parsed separately from raw payload (see below)

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, payload, length,
                                              DeserializationOption::Filter(filter));
  if (err) {
    MQTT_LOG("JSON parse error: %s", err.c_str());
    return;
  }

  // Deferred activeTray sources (resolved after AMS unit loop)
  uint8_t pendingSnowAmsId = 255;   // raw AMS unit id from snow
  uint8_t pendingSnowTrayIdx = 0;
  bool    hasSnowData = false;       // true when snow was parsed for active nozzle

  // Extruder block: parse directly from raw payload (bypasses ArduinoJson
  // filter which strips it due to deep nesting under print.device).
  // - info.size() >= 2: dual nozzle (H2C/H2D) - per-nozzle temp + snow
  // - info.size() == 1: single nozzle - snow only (P-series, X-series and
  //   newer A-series firmware send snow to track the currently-feeding tray
  //   during multi-color prints, distinct from tray_now which reports the
  //   "logically loaded" tray)
  bool extTempSeen = false;   // single nozzle: extruder.info temp, applied with the top-level pair
  float extTemp = 0, extTarget = 0;
  const char* extPos = (const char*)memmem(payload, length, "\"extruder\":", 11);
  if (extPos) {
    const char* objStart = extPos + 11;  // skip past "extruder":
    // Skip whitespace
    while (objStart < payloadEnd && (*objStart == ' ' || *objStart == '\t')) objStart++;
    if (objStart < payloadEnd && *objStart == '{') {
      // Find matching closing brace (mirrors the AMS parser pattern below)
      int depth = 0;
      const char* end = objStart;
      while (end < payloadEnd) {
        if (*end == '{') depth++;
        else if (*end == '}') { depth--; if (depth == 0) { end++; break; } }
        end++;
      }
      if (depth == 0) {
        JsonDocument extDoc;
        if (!deserializeJson(extDoc, objStart, (size_t)(end - objStart))) {
          JsonArray info = extDoc["info"];

          if (info.size() >= 2) {
            if (!s.dualNozzle) Serial.println("MQTT: dual nozzle DETECTED (H2D/H2C)");
            s.dualNozzle = true;

            if (extDoc["state"].is<unsigned int>()) {
              uint32_t st = extDoc["state"].as<unsigned int>();
              s.activeNozzle = (st >> 4) & 0x0F;
              if (s.activeNozzle > 1) s.activeNozzle = 0;
            }
          }
          // Single-nozzle: s.activeNozzle stays at default 0.

          // Snow + per-nozzle temp from extruder.info[]. Single nozzle normally
          // uses print["nozzle_temper"]; the H3C does not (see below).
          for (JsonObject entry : info) {
            if (!entry["id"].is<int>()) continue;
            uint8_t id = entry["id"].as<int>();
            if (id > 1) continue;

            // Per-nozzle temp stored for BOTH nozzles (drives the fixed
            // Nozzle L / Nozzle R gauges); packed as (target << 16) | current.
            if (s.dualNozzle && entry["temp"].is<unsigned int>()) {
              uint32_t packed = entry["temp"].as<unsigned int>();
              s.nozzleTempN[id]   = (float)(packed & 0xFFFF);
              s.nozzleTargetN[id] = (float)(packed >> 16);
            }

            if (id != s.activeNozzle) continue;

            if (entry["snow"].is<unsigned int>()) {
              uint32_t snow = entry["snow"].as<unsigned int>();
              // unit << 8 | tray, both whole bytes (AMS 3H has nine trays).
              uint8_t amsIdx  = (snow == 0xFF) ? 255 : (uint8_t)(snow >> 8);
              uint8_t trayIdx = snow & 0xFF;
              MQTT_LOG("nozzle[%d] snow=%u -> ams=%d tray=%d", id, snow, amsIdx, trayIdx);
              pendingSnowAmsId = amsIdx;
              pendingSnowTrayIdx = trayIdx;
              hasSnowData = true;
            }

            if (entry["temp"].is<unsigned int>()) {
              uint32_t packed = entry["temp"].as<unsigned int>();
              if (s.dualNozzle) {
                s.nozzleTemp   = (float)(packed & 0xFFFF);
                s.nozzleTarget = (float)(packed >> 16);
                s.lastUpdate = millis();
                s.lastPrintDataMs = millis();
                MQTT_LOG("dual nozzle=%d temp=%.0f target=%.0f", s.activeNozzle, s.nozzleTemp, s.nozzleTarget);
              } else {
                extTempSeen = true;
                extTemp   = (float)(packed & 0xFFFF);
                extTarget = (float)(packed >> 16);
              }
            }
          }
        }
      }
    }
  }

  // AMS data: parse from raw payload (deeply nested, same approach as extruder)
  // Search for "ams":{ (outer object, not "ams":[ which is the inner array)
  {
    const char* search = (const char*)payload;
    size_t rem = length;
    const char* amsObj = nullptr;

    while (rem > 6) {
      const char* f = (const char*)memmem(search, rem, "\"ams\":", 6);
      if (!f) break;
      const char* v = f + 6;
      while (v < payloadEnd && (*v == ' ' || *v == '\n' || *v == '\r' || *v == '\t')) v++;
      if (v < payloadEnd && *v == '{') { amsObj = v; break; }
      search = f + 6;
      size_t consumed = (size_t)(search - (const char*)payload);
      rem = (consumed < length) ? (length - consumed) : 0;
    }

    if (amsObj) {
      // Find matching closing brace
      int depth = 0;
      const char* end = amsObj;
      const char* limit = (const char*)payload + length;
      while (end < limit) {
        if (*end == '{') depth++;
        else if (*end == '}') { depth--; if (depth == 0) { end++; break; } }
        end++;
      }
      if (depth == 0) {
        JsonDocument amsDoc;
        if (!deserializeJson(amsDoc, amsObj, (size_t)(end - amsObj))) {
          s.ams.present = true;
          JsonArray units = amsDoc["ams"];
          bool hasUnitsArray = amsDoc["ams"].is<JsonArray>();
          bool hasTraySnapshot = false;
          if (hasUnitsArray) {
            for (JsonObject unit : units) {
              if (unit["tray"].is<JsonArray>()) {
                hasTraySnapshot = true;
                break;
              }
            }
          }

          // tray_now is parsed regardless of nozzle count - used as a fallback
          // when snow is absent. Snow (extruder.info[].snow) takes priority in
          // the activeTray block below since it tracks the currently-feeding
          // tray on multi-color prints, while tray_now reports the "loaded" tray.
          bool hasExplicitTrayNow = amsDoc["tray_now"].is<const char*>();
          uint8_t rawTrayNow = 255;
          if (hasExplicitTrayNow) rawTrayNow = atoi(amsDoc["tray_now"].as<const char*>());

          uint8_t unitIdx = 0;
          if (hasUnitsArray) {
            // --- Pass 1: unit-level data (only when the unit list is present) ---
            // Some AMS messages carry tray_now/vt_tray without the nested unit
            // list. Treat those as partial updates; clearing unitCount there
            // makes the landscape AMS column briefly collapse to the 0-AMS layout.
            AmsUnit prevUnits[AMS_MAX_UNITS];
            memcpy(prevUnits, s.ams.units, sizeof(prevUnits));
            s.ams.unitCount = 0;
            s.ams.anyDrying = false;
            for (uint8_t i = 0; i < AMS_MAX_UNITS; i++) {
              AmsUnit& u = s.ams.units[i];
              uint8_t savedTrayCount = u.trayCount;
              uint16_t savedDryTotal = u.dryTotalMin;
              uint16_t savedDryRemain = u.dryRemainMin;
              u.present = false;
              u.id = 0;
              u.humidity = 0;
              u.humidityRaw = 0;
              u.temp = 0;
              u.trayBase = 0;
              u.zone = AMS_ZONE_NONE;
              u.trayCount = savedTrayCount;
              u.dryTotalMin = savedDryTotal;
              u.dryRemainMin = savedDryRemain;
            }

            for (JsonObject unit : units) {
              if (!unit["id"].is<const char*>()) continue;
              uint8_t uid = atoi(unit["id"].as<const char*>());
              if (unitIdx >= AMS_MAX_UNITS) continue;
              AmsUnit* g = &s.ams.units[unitIdx];
              uint8_t groups = amsTrayGroups(unit, uid, prevUnits);
              if (groups > AMS_MAX_UNITS - unitIdx) groups = AMS_MAX_UNITS - unitIdx;
              JsonArray zones = unit["zone_info"];
              for (uint8_t i = 0; i < groups; i++) {
                g[i].present = true;
                g[i].id = uid;
                g[i].trayBase = i * AMS_TRAYS_PER_UNIT;
                // A zoned or split unit sends partial zones; keep what it left out.
                const AmsUnit& was = prevUnits[unitIdx + i];
                if ((groups > 1 || !zones.isNull()) && was.present && was.id == uid &&
                    was.trayBase == g[i].trayBase) {
                  g[i].humidity = was.humidity;
                  g[i].humidityRaw = was.humidityRaw;
                  g[i].temp = was.temp;
                  g[i].zone = was.zone;
                } else if (groups > 1) {
                  g[i].trayCount = 0;
                  g[i].dryRemainMin = g[i].dryTotalMin = 0;
                }
                amsSetReadings(g[i], unit);
              }
#if HAS_UI_LVGL
              if (zones.isNull() && (!prevUnits[unitIdx].present || prevUnits[unitIdx].id != uid)) g[0].dryMask = 0;
#endif
              int dry = zones.isNull() ? -1 : amsApplyZones(g, groups, zones);
              if (dry < 0 && !unit["dry_time"].isNull()) dry = unit["dry_time"].as<uint16_t>();

              // One drying timer per physical unit: the group in the heated zone.
              uint8_t dg = 0;
              for (uint8_t i = 0; i < groups; i++)
                if (g[i].zone == 0) { dg = i; break; }
              for (uint8_t i = 0; i < groups; i++)
                if (i != dg) { g[i].dryRemainMin = 0; g[i].dryTotalMin = 0; }
              if (dry >= 0) amsSetDryTime(g[dg], dry, unit["dry_setting"]["dry_duration"] | 0);
              if (g[dg].dryRemainMin > 0) s.ams.anyDrying = true;

              s.ams.unitCount += groups;
              unitIdx += groups;
            }
            // Tray-bearing units: derived here rather than in the tray pass so
            // it is also correct on a partial update that carries the unit list
            // without any "tray" arrays.
            s.ams.trayUnitCount = s.ams.unitCount < AMS_TRAY_UNITS
                                  ? s.ams.unitCount : AMS_TRAY_UNITS;
            if (unitIdx > 0) s.lastUpdate = millis();  // AMS data = connection alive
          }

          // --- Pass 2: tray-level data (only full snapshots) ---
          if (hasTraySnapshot) {
            // A split unit listing fewer slots than it has is a delta: keep the rest.
            // (A full list names empty slots too.)
            bool delta = false;
            for (JsonObject unit : units) {
              uint8_t known = 0, groups = 0;
              const uint8_t uid = atoi(unit["id"] | "255");
              for (uint8_t i = 0; i < s.ams.unitCount && i < AMS_TRAY_UNITS; i++)
                if (s.ams.units[i].id == uid) { known += s.ams.units[i].trayCount; groups++; }
              if (groups > 1 && unit["tray"].size() < known) delta = true;
            }
            if (!delta) {
              memset(s.ams.trays, 0, sizeof(s.ams.trays));
              for (auto& t : s.ams.trays) t.remain = -1;

              // Reset external spool - re-populated if vt_tray present in this message
              s.ams.vtPresent = false;
              s.ams.vtType[0] = '\0';
              s.ams.vtColorRgb565 = 0;
            }

            unitIdx = 0;
            for (JsonObject unit : units) {
              if (!unit["id"].is<const char*>()) continue;
              // Tray slots only exist for the first AMS_TRAY_UNITS units. The
              // rest keep their unit-level data from pass 1; a tray of theirs
              // that is actually feeding is picked up by the overflow capture.
              if (unitIdx >= AMS_TRAY_UNITS) continue;
              const uint8_t uid = atoi(unit["id"].as<const char*>());
              uint8_t seqIdx = unitIdx;
              do { unitIdx++; }          // every group of a split unit
              while (unitIdx < s.ams.unitCount && s.ams.units[unitIdx].id == uid &&
                     s.ams.units[unitIdx].trayBase > 0);
              const uint8_t groups = unitIdx - seqIdx;

              JsonArray trays = unit["tray"];
              uint8_t parsedTrays[AMS_TRAY_UNITS] = {0};
              for (JsonObject tray : trays) {
                if (!tray["id"].is<const char*>()) continue;
                uint8_t tid = atoi(tray["id"].as<const char*>());
                uint8_t grp = tid / AMS_TRAYS_PER_UNIT;
                if (grp >= groups || seqIdx + grp >= AMS_TRAY_UNITS) continue;

                uint8_t idx = seqIdx * AMS_TRAYS_PER_UNIT + tid;
                parseTrayFields(tray, s.ams.trays[idx], idx);
                if (groups == 1) parsedTrays[0]++;
                else if (tid % AMS_TRAYS_PER_UNIT >= parsedTrays[grp])
                  parsedTrays[grp] = tid % AMS_TRAYS_PER_UNIT + 1;
              }
              for (uint8_t i = 0; i < groups && seqIdx + i < AMS_TRAY_UNITS; i++) {
                uint8_t& tc = s.ams.units[seqIdx + i].trayCount;
                if (groups == 1 || parsedTrays[i] > tc) tc = parsedTrays[i];
              }
            }
          } else if (hasUnitsArray) {
            MQTT_LOG("AMS partial update - unit data refreshed, keeping cached trays");
          }

          // --- activeTray normalization (after units are populated) ---
          // Priority: snow (currently-feeding tray) > tray_now (logically loaded).
          // During multi-color prints these diverge - snow follows feeder swaps,
          // tray_now stays on the print's primary filament. Matches Bambu Handy /
          // slicer behavior. When snow is absent, tray_now is the only signal.
          //
          // Sentinels (snow and tray_now both use):
          //   255 = no active tray
          //   254 = external spool
          if (hasSnowData) {
            if (pendingSnowAmsId == 254) {
              s.ams.activeTray = 254;
              MQTT_LOG("activeTray: snow external spool (amsId=254)");
            } else if (pendingSnowAmsId == 255) {
              s.ams.activeTray = 255;
              MQTT_LOG("activeTray: snow reports no active tray");
            } else if (pendingSnowAmsId >= 247 && amsHasSplitUnit(s.ams)) {
              // 2.85 mm spool as a virtual slot (247-253), not decoded: show none
              // rather than the tray that fed before it.
              s.ams.activeTray = 255;
            } else {
              uint8_t normalized = normalizeTrayIndex(s.ams, pendingSnowAmsId, pendingSnowTrayIdx);
              if (normalized != 255) {
                s.ams.activeTray = normalized;
                MQTT_LOG("activeTray: snow ams=%d tray=%d -> normalized=%d",
                         pendingSnowAmsId, pendingSnowTrayIdx, s.ams.activeTray);
              } else {
                // Feeding unit doesn't fit in units[] (5+ AMS, e.g. a 2nd
                // AMS HT on H2 series). Capture the tray straight from this
                // message's unit list so the filament swatch stays correct
                // even though the unit itself isn't displayed.
                bool captured = false;
                if (hasTraySnapshot) {
                  for (JsonObject unit : units) {
                    if (!unit["id"].is<const char*>()) continue;
                    if ((uint8_t)atoi(unit["id"].as<const char*>()) != pendingSnowAmsId) continue;
                    for (JsonObject tray : unit["tray"].as<JsonArray>()) {
                      if (!tray["id"].is<const char*>()) continue;
                      if ((uint8_t)atoi(tray["id"].as<const char*>()) != pendingSnowTrayIdx) continue;
                      parseTrayFields(tray, s.ams.ovTray, AMS_TRAY_OVERFLOW);
                      captured = true;
                      break;
                    }
                    break;
                  }
                }
                if (captured) {
                  s.ams.ovUnitId = pendingSnowAmsId;
                  s.ams.ovTrayId = pendingSnowTrayIdx;
                  s.ams.activeTray = AMS_TRAY_OVERFLOW;
                  MQTT_LOG("activeTray: snow ams=%d tray=%d -> overflow capture (%s)",
                           pendingSnowAmsId, pendingSnowTrayIdx, s.ams.ovTray.type);
                } else if (s.ams.activeTray == AMS_TRAY_OVERFLOW &&
                           s.ams.ovUnitId == pendingSnowAmsId &&
                           s.ams.ovTrayId == pendingSnowTrayIdx) {
                  // Partial update without tray data - cached overflow tray
                  // still matches the feeding tray, keep it.
                } else {
                  MQTT_LOG("activeTray: snow ams=%d tray=%d unresolved - keeping cached=%d",
                           pendingSnowAmsId, pendingSnowTrayIdx, s.ams.activeTray);
                }
              }
            }
          } else if (hasExplicitTrayNow && !s.dualNozzle) {
            // Dual nozzle (H2C/H2D): tray_now is unreliable - it can report
            // tray 0 while an AMS HT is feeding (seen on H2C with 5 units).
            // snow is the only trustworthy source there, so never fall back.
            if (rawTrayNow == 254) {
              s.ams.activeTray = 254;  // external spool sentinel
            } else if (rawTrayNow == 255) {
              s.ams.activeTray = 255;  // explicit "no active tray" from printer
            } else {
              uint8_t rawUnit = rawTrayNow / AMS_TRAYS_PER_UNIT;
              uint8_t rawTray = rawTrayNow % AMS_TRAYS_PER_UNIT;
              uint8_t normalized = normalizeTrayIndex(s.ams, rawUnit, rawTray);
              if (normalized != 255) {
                s.ams.activeTray = normalized;
              } else {
                MQTT_LOG("activeTray: tray_now=%d unresolved - keeping cached=%d",
                         rawTrayNow, s.ams.activeTray);
              }
            }
            MQTT_LOG("activeTray: tray_now=%d -> normalized=%d", rawTrayNow, s.ams.activeTray);
          }

          MQTT_LOG("AMS: %d units (%d with trays), active tray=%d, drying=%s",
                   s.ams.unitCount, s.ams.trayUnitCount, s.ams.activeTray,
                   s.ams.anyDrying ? "YES" : "no");
        }
      }
    }
  }

  // External spool (vt_tray)
  {
    const char* vtPos = (const char*)memmem(payload, length, "\"vt_tray\":", 10);
    if (vtPos) {
      const char* v = vtPos + 10;
      while (v < payloadEnd && (*v == ' ' || *v == '\n' || *v == '\r' || *v == '\t')) v++;
      if (v < payloadEnd && *v == '{') {
        JsonDocument vtDoc;
        if (!deserializeJson(vtDoc, v, (size_t)(payloadEnd - v))) {
          if (vtDoc["tray_type"].is<const char*>()) {
            s.ams.vtPresent = true;
            const char* vtColorStr = nullptr;
            if (vtDoc["tray_color"].is<const char*>())
              vtColorStr = vtDoc["tray_color"].as<const char*>();
            if ((!vtColorStr || strlen(vtColorStr) < 6) &&
                vtDoc["cols"].is<JsonArray>() &&
                vtDoc["cols"].size() > 0 &&
                vtDoc["cols"][0].is<const char*>()) {
              vtColorStr = vtDoc["cols"][0].as<const char*>();
            }
            if (vtColorStr)
              s.ams.vtColorRgb565 = bambuColorToRgb565(vtColorStr);
            const char* name = nullptr;
            if (vtDoc["tray_sub_brands"].is<const char*>() &&
                strlen(vtDoc["tray_sub_brands"].as<const char*>()) > 0)
              name = vtDoc["tray_sub_brands"].as<const char*>();
            else
              name = vtDoc["tray_type"].as<const char*>();
            if (name) strlcpy(s.ams.vtType, name, sizeof(s.ams.vtType));
          }
        }
      }
    }
  }

  JsonObject print = doc["print"];
  if (print.isNull()) {
    s.lastUpdate = millis();  // message arrived, but no print data
    return;
  }

  if (mqttDebugLog && print["gcode_state"].is<const char*>()) {
    Serial.printf("MQTT: state=%s progress=%d nozzle=%.0f bed=%.0f\n",
                  print["gcode_state"].as<const char*>(),
                  print["mc_percent"] | -1,
                  print["nozzle_temper"] | -1.0f,
                  print["bed_temper"] | -1.0f);
  }

  // Delta merge: only update fields present in this message.
  // Track whether core print-dashboard fields arrived (for stale recovery).
  bool corePrintData = false;

  if (print["gcode_state"].is<const char*>()) {
    corePrintData = true;
    const char* state = print["gcode_state"];
    setPrinterGcodeStateRaw(s, state);
    s.printing = isPrintingGcodeState(s.gcodeStateId);
  }

  // Current stage: substage shown in place of the ETA line while RUNNING (prep
  // and mid-print filament swaps). Partial pushes omit it - keep the last value.
  if (print["stg_cur"].is<int>()) {
    s.stgCur = (int8_t)(print["stg_cur"].as<int>());
  }

  // Chamber light: track real on/off state for the web UI (treat flashing as on)
  if (print["lights_report"].is<JsonArray>()) {
    for (JsonObject lr : print["lights_report"].as<JsonArray>()) {
      const char* node = lr["node"];
      if (!node) continue;
      if (strcmp(node, "chamber_light") == 0) {
        const char* mode = lr["mode"];
        s.lightState = (mode && strcmp(mode, "off") == 0) ? 0 : 1;
      } else if (strcmp(node, "chamber_light2") == 0) {
        s.hasSecondLight = true;  // H2C/H2D second bar - control it alongside chamber_light
      }
    }
  }

  if (print["mc_percent"].is<int>()) {
    corePrintData = true;
    s.progress = print["mc_percent"].as<int>();
  }

  if (print["mc_remaining_time"].is<int>()) {
    corePrintData = true;
    s.remainingMinutes = print["mc_remaining_time"].as<int>();
  }

  // For dual-nozzle (H2D/H2C): nozzle_temper is the INACTIVE nozzle - skip it
  // Active nozzle temp comes from extruder.info[] parsed above
  // H3C: top-level is not the mounted hotend (40/0 while printing at 220/220),
  // extruder.info is. Other single-nozzle printers report the same in both.
  if (!s.dualNozzle && isH3CSerial(serial)) {
    if (extTempSeen) {
      corePrintData = true;
      s.nozzleTemp   = extTemp;
      s.nozzleTarget = extTarget;
    }
  } else if (!s.dualNozzle) {
    if (print["nozzle_temper"].is<float>()) {
      corePrintData = true;
      s.nozzleTemp = print["nozzle_temper"].as<float>();
    } else if (print["nozzle_temper"].is<int>()) {
      corePrintData = true;
      s.nozzleTemp = print["nozzle_temper"].as<int>();
    }

    if (print["nozzle_target_temper"].is<float>()) {
      corePrintData = true;
      s.nozzleTarget = print["nozzle_target_temper"].as<float>();
    } else if (print["nozzle_target_temper"].is<int>()) {
      corePrintData = true;
      s.nozzleTarget = print["nozzle_target_temper"].as<int>();
    }
  }

  if (print["bed_temper"].is<float>()) {
    corePrintData = true;
    s.bedTemp = print["bed_temper"].as<float>();
  } else if (print["bed_temper"].is<int>()) {
    corePrintData = true;
    s.bedTemp = print["bed_temper"].as<int>();
  }

  if (print["bed_target_temper"].is<float>()) {
    corePrintData = true;
    s.bedTarget = print["bed_target_temper"].as<float>();
  } else if (print["bed_target_temper"].is<int>()) {
    corePrintData = true;
    s.bedTarget = print["bed_target_temper"].as<int>();
  }

  if (print["chamber_temper"].is<float>()) {
    corePrintData = true;
    s.chamberTemp = print["chamber_temper"].as<float>();
  } else if (print["chamber_temper"].is<int>()) {
    corePrintData = true;
    s.chamberTemp = print["chamber_temper"].as<int>();
  } else if (print["ctc"]["info"]["temp"].is<int>()) {
    // ctc.info.temp may be packed: (target << 16) | current — extract current
    corePrintData = true;
    s.chamberTemp = (float)(print["ctc"]["info"]["temp"].as<int>() & 0xFFFF);
  } else if (print["ctc"]["info"]["temp"].is<const char*>()) {
    corePrintData = true;
    s.chamberTemp = (float)((int)atof(print["ctc"]["info"]["temp"].as<const char*>()) & 0xFFFF);
  } else if (print["device"]["ctc"]["info"]["temp"].is<int>()) {
    // H2C/H2D: device.ctc.info.temp — packed: (target << 16) | current
    corePrintData = true;
    s.chamberTemp = (float)(print["device"]["ctc"]["info"]["temp"].as<int>() & 0xFFFF);
  } else if (print["device"]["ctc"]["info"]["temp"].is<const char*>()) {
    corePrintData = true;
    s.chamberTemp = (float)((int)atof(print["device"]["ctc"]["info"]["temp"].as<const char*>()) & 0xFFFF);
  }

  // H2D/H2C fallback: parse ctc.info.temp from raw payload via memmem
  // (ArduinoJson filter may strip device.ctc due to deep nesting in the
  //  large device object — same class of issue as extruder, see line ~284)
  if (s.chamberTemp == 0) {
    const char* ctcPos = (const char*)memmem(payload, length, "\"ctc\":", 6);
    if (ctcPos) {
      size_t remain = (size_t)(payloadEnd - ctcPos);
      size_t searchLen = (remain > 128) ? 128 : remain;
      const char* tempPos = (const char*)memmem(ctcPos, searchLen, "\"temp\":", 7);
      if (tempPos) {
        const char* valStart = tempPos + 7;
        while (valStart < payloadEnd && *valStart == ' ') valStart++;
        int rawVal = atoi(valStart);
        float ctcTemp = (float)(rawVal & 0xFFFF);
        if (ctcTemp > 0 && ctcTemp < 200) {
          s.chamberTemp = ctcTemp;
          corePrintData = true;
          MQTT_LOG("chamber temp from memmem ctc: %.1f", ctcTemp);
        }
      }
    }
  }

  if (print["subtask_name"].is<const char*>()) {
    corePrintData = true;
    const char* name = print["subtask_name"];
    // New job: drop the previous job's filament map before this message's
    // mapping (if any) is applied below.
    if (strncmp(s.subtaskName, name, sizeof(s.subtaskName) - 1) != 0) {
      s.printMapCount = 0;
      s.printMapTotal = 0;
      s.taskId[0] = 0;          // re-sent with the new job; never pair it with the old one
      s.plateIdx = 0;
    }
    strlcpy(s.subtaskName, name, sizeof(s.subtaskName));
    utf8TrimPartial(s.subtaskName);  // drop a UTF-8 char sliced by the buffer
    // Studio calibration wizard jobs are named "*_calib_mode"
    // (BambuStudio get_calib_mode_name: pa_line, flow_rate_coarse, ...).
    size_t snLen = strlen(s.subtaskName);
    s.caliSubtask = snLen >= 11 &&
                    strcmp(s.subtaskName + snLen - 11, "_calib_mode") == 0;
  }

  {
    char tid[sizeof(s.taskId)] = "";
    if (print["task_id"].is<const char*>()) {
      strlcpy(tid, print["task_id"].as<const char*>(), sizeof(tid));
    } else if (print["task_id"].is<long long>()) {
      snprintf(tid, sizeof(tid), "%lld", print["task_id"].as<long long>());
    }
    if (tid[0] && strcmp(tid, s.taskId) != 0) {
      // Different job under the same name: its map and plate come fresh too.
      if (s.taskId[0]) { s.printMapCount = 0; s.printMapTotal = 0; s.plateIdx = 0; }
      strlcpy(s.taskId, tid, sizeof(s.taskId));
    }
  }

  if (print["plate_idx"].is<int>()) {
    s.plateIdx = (uint16_t)constrain(print["plate_idx"].as<int>(), 0, 999);
  } else if (s.plateIdx == 0 && print["gcode_file"].is<const char*>()) {
    // "/data/Metadata/plate_3.gcode": the plate also rides on gcode_file, which
    // comes with the job start even when plate_idx does not.
    const char* pl = strstr(print["gcode_file"].as<const char*>(), "plate_");
    if (pl) s.plateIdx = (uint16_t)constrain(atoi(pl + 6), 0, 999);
  }

  // A present array replaces the whole map (an empty one clears it); absent
  // means "unchanged" like every other delta field.
  if (print["mapping"].is<JsonArrayConst>()) {
    uint8_t n = 0, total = 0;
    for (JsonVariantConst v : print["mapping"].as<JsonArrayConst>()) {
      if (!v.is<long>()) continue;
      long raw = v.as<long>();
      if (raw < 0 || raw >= 0xFFFF) continue;   // 65535 = slicer slot unused
      if (total < 255) total++;
      if (n < PRINT_MAP_MAX) s.printMap[n++] = (uint16_t)raw;
    }
    s.printMapCount = n;
    s.printMapTotal = total;
  }

  // Calibration-print markers (issue #149). Each flag updates only when its
  // source field appears in a push and the printer overwrites all of them at
  // the next print start, so they self-clear on the next normal job. They are
  // deliberately NOT cleared on disconnect: a stale true only skips one plug
  // auto-off, while clearing would open a fire window between reconnect and
  // the full pushall restoring them.
  if (print["print_type"].is<const char*>()) {
    s.caliPrintType = strcmp(print["print_type"].as<const char*>(), "system") == 0;
  }
  if (print["gcode_file"].is<const char*>()) {
    const char* gf = print["gcode_file"].as<const char*>();
    s.caliGcodeFile = strstr(gf, "auto_cali_for_user") != NULL ||
                      strstr(gf, "extrusion_cali") != NULL;
  }

  if (print["layer_num"].is<int>()) {
    corePrintData = true;
    s.layerNum = print["layer_num"].as<int>();
  }

  if (print["total_layer_num"].is<int>()) {
    corePrintData = true;
    s.totalLayers = print["total_layer_num"].as<int>();
  }

  // Fan speeds: prefer fan_gear (packed raw PWM 0-255 per fan) over the legacy
  // *_fan_speed fields (4-bit 0-15). The dispSettings.fanMatchPrinter toggle
  // controls how the raw value is rendered:
  //   - true  : round to nearest 10% (BambuStudio FanControl.cpp: round(pwm/25.5))
  //             which is what the printer's own LCD shows.
  //   - false : 1% precision from fan_gear, exposing real PWM jitter.
  // Heatbreak fan is not packed in fan_gear, so it stays on the 0-15 path.
  auto parseFan = [](JsonVariant v) -> int {
    if (v.is<int>()) return v.as<int>();
    if (v.is<const char*>()) return atoi(v.as<const char*>());
    return -1;
  };
  auto pwmToPct = [](uint8_t b) -> uint8_t {
    if (dispSettings.fanMatchPrinter) {
      // round(pwm * 10 / 255) * 10  -> 0,10,20,...,100
      return (uint8_t)((((uint16_t)b * 10 + 127) / 255) * 10);
    }
    return (uint8_t)(((uint16_t)b * 100 + 127) / 255);
  };
  auto legacyToPct = [](int v) -> uint8_t {
    if (v < 0) v = 0; if (v > 15) v = 15;
    if (dispSettings.fanMatchPrinter) {
      // Match BambuStudio legacy chain: floor(v / 1.5) * 10
      return (uint8_t)(((v * 2) / 3) * 10);
    }
    return (uint8_t)((v * 100) / 15);
  };

  bool gearPresent = print["fan_gear"].is<unsigned int>() || print["fan_gear"].is<int>();
  uint32_t gear = gearPresent ? (uint32_t)print["fan_gear"].as<unsigned int>() : 0;
  if (gearPresent) s.fanGearSeen = true;

  // Per fan: prefer fan_gear when present in this payload. If we've seen fan_gear before
  // on this connection but it's missing from this delta-push, preserve the previous value
  // (the *_fan_speed legacy fields are lower-precision noise that would degrade the reading).
  // Only fall back to the legacy field when we've never seen fan_gear (old firmware/model).
  int oldVal;

  oldVal = parseFan(print["cooling_fan_speed"]);
  if (gearPresent) {
    corePrintData = true; s.coolingFanPct = pwmToPct((uint8_t)(gear & 0xFF));
  } else if (!s.fanGearSeen && oldVal >= 0) {
    corePrintData = true; s.coolingFanPct = legacyToPct(oldVal);
  } else if (oldVal >= 0) {
    corePrintData = true;  // received legacy update on a gear-supporting printer; ignore value
  }

  // big_fan1 is always airduct part 32: the left aux on X2D, but the right one on H3C.
  uint8_t& fan1Pct = isH3CSerial(serial) ? s.auxFanRightPct : s.auxFanPct;
  oldVal = parseFan(print["big_fan1_speed"]);
  if (gearPresent) {
    corePrintData = true; fan1Pct = pwmToPct((uint8_t)((gear >> 8) & 0xFF));
  } else if (!s.fanGearSeen && oldVal >= 0) {
    corePrintData = true; fan1Pct = legacyToPct(oldVal);
  } else if (oldVal >= 0) {
    corePrintData = true;
  }

  // big_fan2_speed has been mapped to chamberFanPct ("Chamber Fan" gauge) since
  // the X1C era. On H2C this same legacy field actually carries the EXHAUST
  // fan value - confirmed via dump (Part 20 / Aux 40 / Exhaust 50): big_fan2=7
  // ≈ 47% matches the 50% exhaust setting, and airduct func=2 (Exhaust) reports
  // the same fan at 50% directly. So on airduct printers (H2C + X2D), "Chamber
  // Fan" and "Exhaust Fan" gauges currently describe the same physical fan.
  // TODO: revisit - either stop populating chamberFanPct on airduct printers
  // (forces users to switch to the Exhaust gauge), or auto-rename the gauge
  // label. Left as-is for now to avoid breaking existing user configs on the
  // pre-airduct fleet (X1C / P-series / A-series) where Chamber Fan is genuine.
  // H3C has a real chamber fan (airduct func 10): it owns chamberFanPct once seen.
  const bool chamberFromAirduct = (s.airductFuncs & (1u << 10)) != 0;
  oldVal = parseFan(print["big_fan2_speed"]);
  if (chamberFromAirduct) {
    if (gearPresent || oldVal >= 0) corePrintData = true;
  } else if (gearPresent) {
    corePrintData = true; s.chamberFanPct = pwmToPct((uint8_t)((gear >> 16) & 0xFF));
  } else if (!s.fanGearSeen && oldVal >= 0) {
    corePrintData = true; s.chamberFanPct = legacyToPct(oldVal);
  } else if (oldVal >= 0) {
    corePrintData = true;
  }

  // heatbreak fan is not packed in fan_gear - stays on the 0-15 legacy scale either way.
  // legacyToPct still honours fanMatchPrinter so all four fan gauges round consistently.
  oldVal = parseFan(print["heatbreak_fan_speed"]);
  if (oldVal >= 0) { corePrintData = true; s.heatbreakFanPct = legacyToPct(oldVal); }

  // device.airduct.parts[] carries clean 0-100 percentages per fan, keyed by
  // func code. Mapping observed across model dumps:
  //   func=0 -> Part fan          (both H2C + X2D)
  //   func=1 -> Aux fan           (H2C single aux)
  //   func=2 -> Exhaust fan       (both H2C + X2D)
  //   func=4 -> Chamber/aux (H2C, unconfirmed - rests at 0 idle)
  //   func=5 -> Left aux fan      (X2D dual-aux)
  //   func=6 -> Right aux fan     (X2D + H3C dual-aux)
  //   func=10 -> Chamber circulation fan (H3C, part id 240)
  // func=1 and func=5 both feed auxFanPct - they're the "primary" aux on each
  // model. When func=6 is also present (X2D/H3C), the GAUGE_AUX_FAN label switches
  // to "L.Aux" to disambiguate from GAUGE_AUX_FAN_RIGHT.
  // Parsed via memmem scan because the ArduinoJson filter strips device.* by
  // depth (same pattern as ams/extruder/ctc above).
  {
    const char* adPos = (const char*)memmem(payload, length, "\"airduct\":", 10);
    if (adPos) {
      const char* objStart = adPos + 10;
      while (objStart < payloadEnd && (*objStart == ' ' || *objStart == '\t')) objStart++;
      if (objStart < payloadEnd && *objStart == '{') {
        int depth = 0;
        const char* end = objStart;
        while (end < payloadEnd) {
          if (*end == '{') depth++;
          else if (*end == '}') { depth--; if (depth == 0) { end++; break; } }
          end++;
        }
        if (depth == 0) {
          JsonDocument adDoc;
          if (!deserializeJson(adDoc, objStart, (size_t)(end - objStart))) {
            JsonArray parts = adDoc["parts"];
            if (parts) {
              for (JsonObject part : parts) {
                if (!part["func"].is<int>() || !part["state"].is<int>()) continue;
                int func = part["func"].as<int>();
                int state = part["state"].as<int>();
                if (func >= 0 && func < 32) s.airductFuncs |= (1u << func);
                if (func == 10) {          // speed is the low byte only
                  if (state < 0 || (state & 0xFF) > 100) continue;
                  state &= 0xFF;
                }
                if (state < 0) state = 0; else if (state > 100) state = 100;
                uint8_t pct = (uint8_t)state;
                switch (func) {
                  case 0: s.coolingFanPct  = pct; corePrintData = true; break;
                  case 1: s.auxFanPct      = pct; corePrintData = true; break;  // H2C aux
                  case 2: s.exhaustFanPct  = pct; corePrintData = true; break;
                  case 5: s.auxFanPct      = pct; corePrintData = true; break;  // X2D left aux
                  case 6: s.auxFanRightPct = pct; corePrintData = true; break;
                  case 10: s.chamberFanPct = pct; corePrintData = true; break;  // H3C
                  default: break;
                }
              }
            }
          }
        }
      }
    }
  }

  // Non-core fields: wifi_signal, spd_lvl, stat - don't count as core print data
  if (print["wifi_signal"].is<const char*>())
    s.wifiSignal = atoi(print["wifi_signal"].as<const char*>());
  else if (print["wifi_signal"].is<int>())
    s.wifiSignal = print["wifi_signal"].as<int>();

  // Printer LAN IP: print.net.info[].ip is a little-endian uint32 (byte0 = first
  // octet). Present in the full pushall payload for both LAN and Cloud printers
  // (the initial pushall is requested in both modes), so this is the only way to
  // learn a cloud-connected printer's local IP (config.ip is LAN-mode only).
  // info[0] is the active interface; info[1] is the unused one (ip=0). Parsed via
  // memmem because the ArduinoJson filter strips it (same pattern as airduct/ctc).
  {
    const char* netPos = (const char*)memmem(payload, length, "\"net\":", 6);
    if (netPos) {
      const char* objStart = netPos + 6;
      while (objStart < payloadEnd && (*objStart == ' ' || *objStart == '\t')) objStart++;
      if (objStart < payloadEnd && *objStart == '{') {
        int depth = 0;
        const char* end = objStart;
        while (end < payloadEnd) {
          if (*end == '{') depth++;
          else if (*end == '}') { depth--; if (depth == 0) { end++; break; } }
          end++;
        }
        if (depth == 0) {
          JsonDocument netDoc;
          if (!deserializeJson(netDoc, objStart, (size_t)(end - objStart))) {
            for (JsonObject iface : netDoc["info"].as<JsonArray>()) {
              if (!iface["ip"].is<unsigned int>()) continue;
              uint32_t raw = iface["ip"].as<unsigned int>();
              if (raw == 0) continue;
              snprintf(s.localIp, sizeof(s.localIp), "%u.%u.%u.%u",
                       (unsigned)(raw & 0xFF), (unsigned)((raw >> 8) & 0xFF),
                       (unsigned)((raw >> 16) & 0xFF), (unsigned)((raw >> 24) & 0xFF));
              break;
            }
          }
        }
      }
    }
  }

  if (print["spd_lvl"].is<int>())
    s.speedLevel = print["spd_lvl"].as<int>();

  // Door sensor: model-specific field and bit layout.
  //   - H2D/H2C (dualNozzle), H2S ("093") and P2S ("22E"): "stat" hex string, bit
  //     0x00800000 = door open.
  //     H2C sends 9+ hex digits (>32 bit), must use strtoull.
  //     Note: X1C also sends "stat" but with different semantics (bit 23 is
  //     always set there), so gate this path to H2/P2S printers.
  //   - X1C ("00M"), X1E ("03W"): "home_flag" int, bit 23 = door open.
  //     Matches ha-bambulab convention.
  //   - P1/A1: no door sensor - nothing to parse.
  if (usesStatDoorSensor(s.dualNozzle, serial) && print["stat"].is<const char*>()) {
    uint64_t statVal = strtoull(print["stat"].as<const char*>(), nullptr, 16);
    bool wasOpen = s.doorOpen;
    s.doorOpen = (statVal & 0x00800000ULL) != 0;
    const char* source = isP2SSerial(serial) ? "P2S stat" : isH3CSerial(serial) ? "H3C stat" : "H2 stat";
    if (!s.doorSensorPresent) {
      s.doorSensorPresent = true;
      MQTT_LOG("door sensor detected (%s=0x%llX, door=%s)", source, statVal, s.doorOpen ? "OPEN" : "CLOSED");
    } else if (s.doorOpen != wasOpen) {
      MQTT_LOG("door %s (%s=0x%llX)", s.doorOpen ? "OPENED" : "CLOSED", source, statVal);
    }
  } else if (usesHomeFlagDoorSensor(serial) && print["home_flag"].is<int32_t>()) {
    uint32_t homeFlag = (uint32_t)print["home_flag"].as<int32_t>();
    bool wasOpen = s.doorOpen;
    s.doorOpen = (homeFlag & (1UL << 23)) != 0;
    if (!s.doorSensorPresent) {
      s.doorSensorPresent = true;
      MQTT_LOG("door sensor detected (home_flag=0x%08X, door=%s)", homeFlag, s.doorOpen ? "OPEN" : "CLOSED");
    } else if (s.doorOpen != wasOpen) {
      MQTT_LOG("door %s (home_flag=0x%08X)", s.doorOpen ? "OPENED" : "CLOSED", homeFlag);
    }
  }

#if HAS_HMS_UI
  // print.print_error: single uint32, 0 = none. An absent key preserves the
  // previous value. printErrorSeen exists so booting straight into an error
  // initializes quietly instead of reading as a 0 -> nonzero edge.
  if (print["print_error"].is<unsigned int>()) {
    uint32_t pe = print["print_error"].as<unsigned int>();
    if (mqttDebugLog && (!s.printErrorSeen || pe != s.printError))
      Serial.printf("MQTT: print_error %08X -> %08X%s\n",
                    s.printErrorSeen ? s.printError : 0u, pe,
                    s.printErrorSeen ? "" : " (first sight)");
    s.printError = pe;
    s.printErrorSeen = true;
  }

  // print.hms: array of {attr, code, ts_boot, ts_unix}. ts_* change on every
  // report, so identity is the (attr, code) pair alone — never compare the
  // array by raw equality. Absent key preserves state, empty array clears it.
  if (print["hms"].is<JsonArray>()) {
    JsonArray hmsArr = print["hms"].as<JsonArray>();
    s.hmsCount = 0;
    s.hmsTotal = 0;
    s.hmsSuppressed = 0;
    bool sawRejectedCmd = false;
    for (JsonObject e : hmsArr) {
      if (!e["attr"].is<unsigned int>() || !e["code"].is<unsigned int>()) continue;
      uint32_t attr = e["attr"].as<unsigned int>();
      uint32_t code = e["code"].as<unsigned int>();
      // Two reasons to drop a code, both applied here - before hmsTotal, before
      // the baseline set, before the sorted list - so a dropped code cannot
      // reach any surface. Bambu describes every code it means a user to see,
      // so one it registers and ships no wording for is silent on the printer's
      // own screen and in Bambu Studio too (issue #164); and the mute list holds
      // the described codes we deliberately show elsewhere instead.
      //
      // FATAL is exempt from the first rule. hmsIsDescribed() really answers
      // "does the table THIS BUILD shipped with describe it", and that table is
      // a snapshot - release.py refreshes only the browser mirror, so a fielded
      // device's key set moves only when someone regenerates the headers by
      // hand. A severity-1 code Bambu adds for a printer released after that
      // would otherwise go completely dark: no badge, no alert, no portal row,
      // dashboard green while the machine is stopped. An unknown fatal that
      // says nothing useful still beats a fatal that says nothing at all. New
      // models are exactly where new codes appear - #164 came from an X2D.
      //
      // The mute list is deliberately not severity-gated: it names two specific
      // codes, and a named code is a decision, not a guess about a snapshot.
      const uint8_t sev = hmsSeverityOf(code);
      const bool undescribed = (sev != 1) && !hmsIsDescribed(serial, attr, code);
      // Muting the door needs the door indicator to actually exist on this
      // printer. doorOpen/doorSensorPresent come only from the `stat` bit and
      // home_flag bit 23, never from HMS, so on a printer that reports an open
      // door through this advisory alone the indicator is never drawn - and
      // muting it as "shown elsewhere" would leave it shown nowhere. The door
      // fields are parsed earlier in this same report, so this reads current.
      const bool muted = hmsIsMuted(attr, code) && s.doorSensorPresent;
      if (undescribed || muted) {
        if (s.hmsSuppressed < 255) s.hmsSuppressed++;
        if (s.hmsSuppressed <= HMS_SUPPRESSED_MAX) {
          s.hmsSuppressedCodes[s.hmsSuppressed - 1].attr = attr;
          s.hmsSuppressedCodes[s.hmsSuppressed - 1].code = code;
        }
        if (mqttDebugLog)
          Serial.printf("MQTT:   %04X-%04X-%04X-%04X suppressed (%s)\n",
                        (unsigned)(attr >> 16), (unsigned)(attr & 0xFFFF),
                        (unsigned)(code >> 16), (unsigned)(code & 0xFFFF),
                        undescribed ? "not described by Bambu" : "muted: shown elsewhere");
        continue;
      }
      // Claim the refusal if it landed right after our own control publish:
      // errorBadgeFor() mutes everyone else's. Latched, not windowed - the alert
      // must outlive the window while the code still stands.
      if (hmsIsRejectedCommand(attr, code)) {
        sawRejectedCmd = true;
        if (s.ctrlCmdSentMs != 0 &&
            millis() - s.ctrlCmdSentMs < HMS_OWN_CMD_WINDOW_MS)
          s.hmsOwnCmdRejected = true;
      }
      if (s.hmsTotal < 255) s.hmsTotal++;
      // Every entry is scanned, not just the ones we keep: the baseline set and
      // the worst-severity ranking must see the whole report.
      if (baselineWindow) hmsAddBaseline(s, attr, code);
      hmsInsertSorted(s, attr, code);
    }
    // Code gone - drop the claim so the next one is judged on its own timing.
    if (!sawRejectedCmd) s.hmsOwnCmdRejected = false;
    s.hmsOverflow = s.hmsTotal > s.hmsCount;
    // The subset is sorted worst-first, so hms[0] is the worst of the whole
    // report even when the tail was dropped.
    s.hmsWorstSeverity = s.hmsCount > 0 ? hmsSeverityOf(s.hms[0].code) : 0;

    // Logged even when empty, and deliberately so: "hms: []" and an omitted
    // hms key are different answers to how this printer clears a condition,
    // and the callback line above already proves a report arrived. No line
    // here after a callback line means the key was absent.
    if (mqttDebugLog) {
      // hmsTotal counts described entries only, so print what the printer sent
      // alongside it - otherwise a report that was entirely suppressed reads as
      // an empty one and the individual "suppressed" lines above look unrelated.
      Serial.printf("MQTT: hms %u reported, %u described (kept %u%s)%s\n",
                    (unsigned)(s.hmsTotal + s.hmsSuppressed), s.hmsTotal, s.hmsCount,
                    s.hmsOverflow ? ", overflow" : "",
                    baselineWindow ? " [baseline window]" : "");
      for (uint8_t i = 0; i < s.hmsCount; i++)
        Serial.printf("MQTT:   %04X-%04X-%04X-%04X sev=%u%s\n",
                      (unsigned)(s.hms[i].attr >> 16), (unsigned)(s.hms[i].attr & 0xFFFF),
                      (unsigned)(s.hms[i].code >> 16), (unsigned)(s.hms[i].code & 0xFFFF),
                      hmsSeverityOf(s.hms[i].code),
                      hmsIsBaseline(s, s.hms[i].attr, s.hms[i].code) ? " baseline" : "");
    }
  }
#endif  // HAS_HMS_UI

  s.lastUpdate = millis();
  if (corePrintData) s.lastPrintDataMs = millis();
}

// ---------------------------------------------------------------------------
//  MQTT callback — routes to correct printer slot by serial in topic
// ---------------------------------------------------------------------------
static void mqttCallback(char* topic, byte* payload, unsigned int length) {
  compatWdtReset();

  // Extract serial from topic: "device/{serial}/report"
  const char* start = topic + 7;  // skip "device/"
  const char* end = strchr(start, '/');
  if (!end) return;
  size_t serialLen = end - start;

  MqttConn* c = findConnBySerial(start, serialLen);
  if (!c) {
    MQTT_LOG("callback: unknown serial in the topic");
    return;
  }

  c->diag.messagesRx++;
  MQTT_LOG("[%d] callback #%u len=%u", c->slotIndex, c->diag.messagesRx, length);

  c->gotDataSinceConnect = true;
  BambuState& s = printers[c->slotIndex].state;
  const char* cfgSerial = printers[c->slotIndex].config.serial;

  bool baselineWindow = false;
#if HAS_HMS_UI
  baselineWindow = c->hmsBaselineOpen;
#endif

  parseMqttPayload(payload, length, s, cfgSerial, baselineWindow);

#if HAS_HMS_UI
  // Close the window on the first report after the baseline pushall went out —
  // that report is itself still baseline (see the MqttConn comment).
  // A salvaged report carries no HMS, so it cannot be the baseline reply.
  if (c->hmsBaselineOpen && c->hmsBaselineSeal && !s_rxSalvaged) {
    c->hmsBaselineOpen = false;
    c->hmsBaselineSeal = false;
    MQTT_LOG("[%d] HMS baseline window closed, %u standing code(s)%s",
             c->slotIndex, s.hmsBaselineCount, s.hmsBaselineSaturated ? " (saturated)" : "");
  }
#endif
}

// An expired cloud token shows up as CONNACK 4 or 5. If the user chose to store
// their password, sign in again right here instead of leaving the device dark
// until somebody opens the portal. Accounts with 2FA never get this far - the
// sign-in code drops a password it cannot use on its own.
//
// Rate-limited hard: a wrong stored password would otherwise re-post
// credentials on every reconnect, and Bambu bans on connection churn.
static bool tryStoredPasswordRelogin(uint8_t slot) {
  static uint32_t lastAttempt = 0;
  const uint32_t RETRY_INTERVAL_MS = 15UL * 60UL * 1000UL;

  if (!cloudLoginCanAutoRefresh()) return false;

  uint32_t now = millis();
  if (lastAttempt != 0 && now - lastAttempt < RETRY_INTERVAL_MS) return false;
  lastAttempt = now;

  MQTT_LOG("[%d] cloud token rejected — signing in again with the stored password", slot);
  if (!cloudLoginRefreshStored()) {
    MQTT_LOG("[%d] stored-password sign-in failed: %s", slot, cloudLoginMessage());
    return false;
  }
  MQTT_LOG("[%d] token renewed", slot);
  return true;
}

// Cloud: how long to wait after the failure just counted.
static unsigned long cloudRetryDelay(const MqttConn& c) {
  unsigned long base = BAMBU_CLOUD_RETRY_BASE_MS;
  for (uint16_t i = 1; i < c.consecutiveFails && base < BAMBU_CLOUD_RETRY_CAP_MS; i++) base *= 2;
  if (base > BAMBU_CLOUD_RETRY_CAP_MS) base = BAMBU_CLOUD_RETRY_CAP_MS;
  if (c.authRefusals >= BAMBU_CLOUD_REFUSED_MAX) base = BAMBU_CLOUD_REFUSED_MS;
  return base - base / 4 + esp_random() % (base / 2);
}

// ---------------------------------------------------------------------------
//  Reconnect one connection
// ---------------------------------------------------------------------------
static void reconnectConn(MqttConn& c) {
  PrinterConfig& cfg = printers[c.slotIndex].config;

  if (cfg.mode == CONN_LOCAL && strlen(cfg.ip) == 0) {
    MQTT_LOG("[%d] skip: no IP configured", c.slotIndex);
    return;
  }
  if (cfg.mode == CONN_LOCAL && strlen(cfg.serial) == 0) {
    MQTT_LOG("[%d] skip: no serial configured (needed for MQTT topic)", c.slotIndex);
    return;
  }
  if (isCloudMode(cfg.mode) && strlen(cfg.cloudUserId) == 0) {
    MQTT_LOG("[%d] skip: no cloudUserId — token may be missing or invalid, re-login via web UI", c.slotIndex);
    return;
  }
  if (isCloudMode(cfg.mode) && strlen(cfg.serial) == 0) {
    MQTT_LOG("[%d] skip: no serial configured", c.slotIndex);
    return;
  }

  unsigned long now = millis();

  // Cloud waits are drawn when the failure happens; LAN steps through phases.
  unsigned long interval = BAMBU_RECONNECT_INTERVAL;
  if (isCloudMode(cfg.mode)) {
    interval = c.retryDelayMs;
  } else if (c.consecutiveFails >= BAMBU_BACKOFF_PHASE1 + BAMBU_BACKOFF_PHASE2) {
    interval = BAMBU_BACKOFF_PHASE3_MS;
  } else if (c.consecutiveFails >= BAMBU_BACKOFF_PHASE1) {
    interval = BAMBU_BACKOFF_PHASE2_MS;
  }
  // Powered-off printer: the TCP probe never reaches a broker, so no backoff
  if (c.printerUnreachable) interval = BAMBU_OFFLINE_PROBE_MS;
  if (c.yielded) interval = BAMBU_YIELD_RETRY_MS;

  // First attempt is immediate; subsequent attempts respect the interval
  if (c.diag.lastAttemptMs && now - c.lastReconnectAttempt < interval) return;

  c.diag.lastAttemptMs = now;
  c.lastReconnectAttempt = now;
  c.yielded = false;
  c.retryDelayMs = BAMBU_CLOUD_RETRY_BASE_MS;   // for the exits below that count no failure

  MQTT_LOG("[%d] === reconnect (attempts=%u probes=%u fails=%u, interval=%lus) [%s] ===",
           c.slotIndex, c.diag.attempts, c.diag.probes, c.consecutiveFails, interval / 1000,
           isCloudMode(cfg.mode) ? "CLOUD" : "LOCAL");
  MQTT_LOG("[%d] serial=%s heap=%u WiFi=%d", c.slotIndex, logId(cfg.serial), ESP.getFreeHeap(), WiFi.status());

  // For cloud: force-release old TLS/MQTT objects before reconnecting.
  // This ensures a clean TLS handshake with no stale session state.
  if (isCloudMode(cfg.mode) && c.tls) {
    c.tls->stop();
    releaseClients(c);
  }

  if (!ensureClients(c)) {
    MQTT_LOG("[%d] ensureClients() FAILED", c.slotIndex);
    c.diag.attempts++;
    c.diag.lastRc = -10;   // not a network failure: no heap for TLS / buffers
    c.consecutiveFails++;
    c.retryDelayMs = cloudRetryDelay(c);
    c.lastReconnectAttempt = millis();  // respect backoff on OOM
    return;
  }
  if (c.mqtt->connected()) return;

  // TCP reachability test (local mode only)
  if (cfg.mode == CONN_LOCAL) {
    WiFiClient tcp;
    tcp.setTimeout(1);
    MQTT_LOG("[%d] TCP test to %s:%d...", c.slotIndex, cfg.ip, BAMBU_PORT);
    unsigned long tcpT0 = millis();
    c.diag.tcpOk = tcp.connect(cfg.ip, BAMBU_PORT);
    MQTT_LOG("[%d] TCP test %s in %lums", c.slotIndex, c.diag.tcpOk ? "OK" : "FAILED", millis() - tcpT0);
    tcp.stop();
    c.printerUnreachable = !c.diag.tcpOk;
    if (!c.diag.tcpOk) {
      MQTT_LOG("[%d] Printer not reachable on network!", c.slotIndex);
      c.diag.probes++;
      c.diag.lastRc = -2;
      return;
    }
  } else {
    c.diag.tcpOk = true;
    c.printerUnreachable = false;
  }
  c.diag.attempts++;

  // Client ID: cloud says who we are, plus a random part so that a session the
  // broker has not cleaned up yet cannot collide. Kept within the 23 characters
  // every MQTT 3.1.1 broker must accept. LAN uses a deterministic ID.
  char clientId[32];
  if (isCloudMode(cfg.mode)) {
    snprintf(clientId, sizeof(clientId), "BambuHelper-%08x", (uint32_t)esp_random());
  } else {
    snprintf(clientId, sizeof(clientId), "bambu_%08x_%d",
             (uint32_t)(ESP.getEfuseMac() & 0xFFFFFFFF), c.slotIndex);
  }

  unsigned long t0 = millis();
  compatWdtReset();

  bool connected = false;
  if (isCloudMode(cfg.mode)) {
    char tokenBuf[1200];
    if (!loadCloudToken(tokenBuf, sizeof(tokenBuf))) {
      MQTT_LOG("[%d] No cloud token in NVS!", c.slotIndex);
      c.diag.lastRc = -2;
      return;
    }
    MQTT_LOG("[%d] connect(id=%s, user=%s) [CLOUD]...", c.slotIndex, clientId, logId(cfg.cloudUserId));
    if (c.io) c.io->reset();
    connected = c.mqtt->connect(clientId, cfg.cloudUserId, tokenBuf);
    memset(tokenBuf, 0, sizeof(tokenBuf));
  } else {
    MQTT_LOG("[%d] connect(id=%s, user=%s) [LOCAL]...", c.slotIndex, clientId, BAMBU_USERNAME);
    if (c.io) c.io->reset();
    connected = c.mqtt->connect(clientId, BAMBU_USERNAME, cfg.accessCode);
  }

  if (connected) {
    c.authRefusals = 0;
    c.wasConnected = true;   // else a drop before the next pass goes uncounted
    char topic[64];
    snprintf(topic, sizeof(topic), "device/%s/report", cfg.serial);
    if (!c.mqtt->subscribe(topic)) {
      MQTT_LOG("[%d] subscribe FAILED for %s — disconnecting", c.slotIndex, logId(cfg.serial));
      c.mqtt->disconnect();
      c.wasConnected = false;   // counted right here
      c.consecutiveFails++;
      c.retryDelayMs = cloudRetryDelay(c);
      c.diag.lastRc = -2;
      return;
    }

    printers[c.slotIndex].state.connected = true;
    // LAN only: a success clears the backoff unless the last one was moments ago.
    // Cloud waits until the session has held, see handleConn().
    if (!isCloudMode(cfg.mode) && (c.connectTime == 0 || millis() - c.connectTime >= BAMBU_SHORT_SESSION_MS))
      c.consecutiveFails = 0;
    c.connectTime = millis();
    c.diag.connectTime = c.connectTime;
    c.initialPushallSent = false;
    c.gotDataSinceConnect = false;
#if HAS_HMS_UI
    // BambuState is NOT wiped on reconnect (only initConnSlot and settings load
    // memset it), so the baseline has to be rebuilt explicitly here.
    {
      BambuState& bs = printers[c.slotIndex].state;
      bs.hmsBaselineCount = 0;
      bs.hmsBaselineSaturated = false;
      bs.printErrorSeen = false;
    }
    c.hmsBaselineOpen = true;
    c.hmsBaselineSeal = false;
#endif
    c.diag.lastRc = 0;
    c.diag.connectDurMs = millis() - t0;
    MQTT_LOG("[%d] CONNECTED in %lums, subscribed to %s", c.slotIndex, c.diag.connectDurMs, logId(cfg.serial));
  } else {
    printers[c.slotIndex].state.connected = false;
    c.consecutiveFails++;
    c.diag.lastRc = c.mqtt->state();
    const bool refused = c.diag.lastRc == 4 || c.diag.lastRc == 5;
    if (!refused) c.authRefusals = 0;
    else if (c.authRefusals < 255) c.authRefusals++;
    c.retryDelayMs = cloudRetryDelay(c);
    c.diag.connectDurMs = millis() - t0;
    MQTT_LOG("[%d] CONNECT FAILED rc=%d (%s) took %lums",
             c.slotIndex, c.diag.lastRc, mqttRcToString(c.diag.lastRc), c.diag.connectDurMs);
    if (isCloudMode(cfg.mode)) {
      MQTT_LOG("[%d] config: serial=%s userId=%s region=%d",
               c.slotIndex, logId(cfg.serial), logId(cfg.cloudUserId), cfg.region);
      if (refused) {
        if (tryStoredPasswordRelogin(c.slotIndex)) {
          mqttTokenChanged();
        } else {
          MQTT_LOG("[%d] Cloud token may be expired — re-login via web UI", c.slotIndex);
        }
      }
    } else {
      MQTT_LOG("[%d] config: ip=%s serial=%s code_len=%d",
               c.slotIndex, cfg.ip, logId(cfg.serial), (int)strlen(cfg.accessCode));
    }
  }
}

// ---------------------------------------------------------------------------
//  Handle one connection (loop, pushall, stale)
// ---------------------------------------------------------------------------
static void handleConn(MqttConn& c) {
  PrinterConfig& cfg = printers[c.slotIndex].config;
  BambuState& s = printers[c.slotIndex].state;

  bool isConnected = c.mqtt && c.mqtt->connected();
  const bool cloud = isCloudMode(cfg.mode);

  // Detect connected->disconnected transition for diagnostics
  if (!isConnected && c.wasConnected) {
    int rc = c.mqtt ? c.mqtt->state() : -99;
    unsigned long alive = c.connectTime > 0 ? millis() - c.connectTime : 0;
    char errBuf[64] = {0};
    int tlsErr = c.tls ? c.tls->lastError(errBuf, sizeof(errBuf)) : 0;
    bool tlsConn = c.tls ? c.tls->connected() : false;
    int tlsAvail = c.tls ? c.tls->available() : -1;
    MQTT_LOG("[%d] *** DISCONNECTED rc=%d (%s) after %lums, msgs=%u pushall=%d",
             c.slotIndex, rc, mqttRcToString(rc), alive,
             c.diag.messagesRx, (int)c.initialPushallSent);
    MQTT_LOG("[%d] *** TLS: connected=%d available=%d lastError=%d [%s]",
             c.slotIndex, tlsConn, tlsAvail, tlsErr, errBuf);
    if (cloud) {
      // The broker may accept a session and drop it at once: that is a failure
      // too. After a good session, wait a random moment - when the broker goes
      // down, every device loses it in the same second.
      if (alive < BAMBU_SHORT_SESSION_MS) c.consecutiveFails++;
      c.retryDelayMs = c.consecutiveFails > 0 ? cloudRetryDelay(c)
                                              : esp_random() % BAMBU_CLOUD_DROP_SPREAD_MS;
      c.lastReconnectAttempt = millis();
    }
  } else if (isConnected && cloud && c.consecutiveFails > 0 &&
             millis() - c.connectTime >= BAMBU_SHORT_SESSION_MS) {
    c.consecutiveFails = 0;   // only a session that holds resets the backoff
  }
  c.wasConnected = isConnected;
  c.diag.fails = c.consecutiveFails;
  c.diag.retryDelayMs = cloud && !isConnected ? c.retryDelayMs : 0;

  if (isConnected) {
    c.mqtt->loop();
    isConnected = c.mqtt->connected();  // re-evaluate: loop() can disconnect
  }

  if (!isConnected) {
    // Grace period: don't flag as disconnected until gone for 3s.
    // This prevents screen flicker on momentary cloud drops.
    if (c.disconnectSince == 0) {
      c.disconnectSince = millis();
    }
    const bool back = c.yielded && millis() - c.lastReconnectAttempt >= BAMBU_YIELD_RETRY_MS;
    if (!back && s.connected && millis() - c.disconnectSince < 3000) {
      return;  // still within grace period, skip reconnect
    }
    s.connected = false;
    c.diag.connectTime = 0;
    reconnectConn(c);
  } else {
    c.disconnectSince = 0;  // reset grace timer on healthy connection

    // Initial pushall: request full status once after connecting.
    // Cloud also gets this — without it, display shows "waiting" until
    // the broker naturally sends a full status (can take minutes).
    if (!c.initialPushallSent && c.connectTime > 0 &&
        millis() - c.connectTime > BAMBU_PUSHALL_INITIAL_DELAY) {
      compatWdtReset();
      if (requestPushall(c, PUSHALL_INITIAL)) {
        c.initialPushallSent = true;
#if HAS_HMS_UI
        c.hmsBaselineSeal = true;  // its reply is the last baseline report
#endif
      }
    }

    // Fast periodic pushall and retry: LAN only. Repeated publish to the request
    // topic may trigger access_denied (TLS alert 49) on the cloud broker.
    if (!isCloudMode(cfg.mode)) {
      if (c.initialPushallSent && !c.gotDataSinceConnect &&
          millis() - c.lastPushallRequest > 10000) {
        MQTT_LOG("[%d] No data after pushall, retrying...", c.slotIndex);
        compatWdtReset();
        requestPushall(c, PUSHALL_RETRY_NO_DATA);
      }

      if (c.initialPushallSent && c.gotDataSinceConnect &&
          millis() - c.lastPushallRequest > BAMBU_PUSHALL_INTERVAL) {
        compatWdtReset();
        requestPushall(c, PUSHALL_PERIODIC);
      }
    } else {
      // Cloud: low-rate periodic pushall. While NOT printing: the cloud broker
      // sometimes drops the IDLE->RUNNING state delta to a subscriber, leaving
      // us stuck on the clock screen during an already-running print (only a
      // manual Handy refresh nudges it). A 5-min poll bounds detection latency.
      // While printing: keeps the live stream from running dry between requests.
      // gotDataSinceConnect gate avoids pinging an offline printer's topic.
      // Spacing is measured off lastPushallRequest, so it naturally coalesces
      // with recovery pushalls.
      const unsigned long interval = s.printing ? BAMBU_CLOUD_PRINT_PUSHALL_INTERVAL
                                                : BAMBU_CLOUD_IDLE_PUSHALL_INTERVAL;
      if (c.initialPushallSent && c.gotDataSinceConnect &&
          millis() - c.lastPushallRequest > interval) {
        compatWdtReset();
        requestPushall(c, s.printing ? PUSHALL_PERIODIC : PUSHALL_PERIODIC_IDLE);
      }
    }
  }

  // Stale detection uses two freshness signals:
  // - lastPrintDataMs: core dashboard fields (temps, fans, progress, state)
  // - lastUpdate: any MQTT message at all (connection alive)
  //
  // Key rule: if lastUpdate is fresh (messages flowing) but lastPrintDataMs
  // is stale, the printer is ALIVE but not sending core data. In that case
  // send a rate-limited recovery pushall but NEVER clear to IDLE/UNKNOWN -
  // showing "Ready" during an active print is worse than showing stale data.
  //
  // Clear to IDLE only when the connection itself is dead (lastUpdate stale).

  unsigned long connStaleMs = cloud ? BAMBU_STALE_TIMEOUT * 5 : BAMBU_STALE_TIMEOUT;
  bool connAlive = s.lastUpdate > 0 && (millis() - s.lastUpdate <= connStaleMs);

  // Cloud recovery pushall rate limit: at most one per 2 minutes.
  bool cloudPushallThrottled = cloud &&
      c.lastPushallRequest > 0 && millis() - c.lastPushallRequest < 120000;

  // Cloud recovery cooldown: after a recovery resolves, don't re-enter for 5 min.
  // Prevents chatty recovery cycles when cloud has frequent >120s gaps in core data.
  bool recoveryCooldown = cloud &&
      c.lastRecoveryResolvedMs > 0 && millis() - c.lastRecoveryResolvedMs < 300000;

  // Re-arm hot-FINISH detection whenever state has left FINISH. The FINISH->RUNNING
  // transition goes through the s.printing branch below, which returns before any
  // per-state catch-all could fire — so the reset has to live up here.
  if (s.gcodeStateId != GCODE_FINISH) {
    c.hotFinishArmed = false;
    c.hotFinishHintConsumed = false;
  }

  // --- Active print: core data freshness ---
  if (s.printing) {
    unsigned long printStaleMs = cloud ? BAMBU_PRINT_STALE_TIMEOUT : BAMBU_STALE_TIMEOUT;
    bool coreStale = s.lastPrintDataMs > 0 && millis() - s.lastPrintDataMs > printStaleMs;

    if (coreStale && connAlive) {
      // Messages flowing but no core print data - send recovery pushall (rate-limited).
      // Keep showing printing screen with stale values.
      if (isConnected && c.stalePushallSentMs == 0 && !cloudPushallThrottled && !recoveryCooldown) {
        MQTT_LOG("[%d] core print data stale - sending recovery pushall", c.slotIndex);
        compatWdtReset();
        if (requestPushall(c, PUSHALL_RECOVERY_PRINT))
          c.stalePushallSentMs = millis();
      }
      // Don't give up - connection is alive, keep printing screen
    } else if (coreStale && !connAlive) {
      // Connection truly dead - no messages at all for connStaleMs.
      if (isConnected && c.stalePushallSentMs == 0) {
        MQTT_LOG("[%d] connection dead during print - sending recovery pushall", c.slotIndex);
        compatWdtReset();
        if (requestPushall(c, PUSHALL_RECOVERY_CONN_DEAD))
          c.stalePushallSentMs = millis();
      } else if (c.stalePushallSentMs == 0 ||
                 millis() - c.stalePushallSentMs > 30000) {
        // Recovery pushall sent 30s ago with no response - give up
        MQTT_LOG("[%d] no response to recovery pushall - clearing print state", c.slotIndex);
        s.printing = false;
        setPrinterGcodeStateCanonical(s, GCODE_IDLE);
        c.stalePushallSentMs = 0;
      }
    } else {
      if (c.stalePushallSentMs > 0) c.lastRecoveryResolvedMs = millis();
      c.stalePushallSentMs = 0;  // core data is fresh
    }

  // --- FINISH: core data freshness ---
  } else if (s.gcodeStateId == GCODE_FINISH) {
    unsigned long printStaleMs = cloud ? BAMBU_PRINT_STALE_TIMEOUT : BAMBU_STALE_TIMEOUT;
    unsigned long finishHoldMs = printStaleMs;
    if (dpSettings.finishDisplayMins > 0) {
      unsigned long configuredHoldMs = (unsigned long)dpSettings.finishDisplayMins * 60000UL;
      if (configuredHoldMs > finishHoldMs) finishHoldMs = configuredHoldMs;
    }

    if (s.lastPrintDataMs > 0 && millis() - s.lastPrintDataMs > finishHoldMs) {
      if (connAlive && isConnected && c.stalePushallSentMs == 0 && !cloudPushallThrottled && !recoveryCooldown) {
        MQTT_LOG("[%d] stale finish - sending recovery pushall", c.slotIndex);
        compatWdtReset();
        if (requestPushall(c, PUSHALL_RECOVERY_FINISH))
          c.stalePushallSentMs = millis();
      } else if (!connAlive &&
                 (c.stalePushallSentMs == 0 || millis() - c.stalePushallSentMs > 30000)) {
        MQTT_LOG("[%d] stale finish, connection dead - clearing cached state", c.slotIndex);
        clearLiveMetrics(s);
        setPrinterGcodeStateCanonical(s, GCODE_UNKNOWN);
        c.stalePushallSentMs = 0;
      }
    }
    // Don't reset stalePushallSentMs here - one recovery pushall per
    // FINISH is enough.  Resetting would create an infinite loop every
    // finishHoldMs minutes, risking cloud error 49.
    // stalePushallSentMs resets naturally when state leaves FINISH.

    // Hot-target recovery (mirrors the IDLE/Hot branch). If cloud forwards
    // target deltas but drops the gcode_state delta, our cached state stays
    // FINISH while heater targets jump for the new print. ARMING is a pure
    // state observation - it must NOT be throttle-gated, otherwise the device
    // can sit through the throttle window with targets briefly cold, miss the
    // arming, and then never recover when targets go hot. The pushall send
    // remains gated by throttle/cooldown.
    if (cloud && connAlive) {
      bool coldFinish = (s.nozzleTarget <= 50.0f && s.bedTarget <= 30.0f);
      bool hotFinish  = (s.nozzleTarget > 50.0f || s.bedTarget > 30.0f);

      if (coldFinish) c.hotFinishArmed = true;

      if (c.hotFinishArmed && hotFinish && !c.hotFinishHintConsumed &&
          !cloudPushallThrottled && !recoveryCooldown) {
        MQTT_LOG("[%d] hot FINISH (nT=%.0f bT=%.0f) - recovery pushall",
                 c.slotIndex, s.nozzleTarget, s.bedTarget);
        compatWdtReset();
        if (requestPushall(c, PUSHALL_RECOVERY_FINISH_HOT))
          c.hotFinishHintConsumed = true;
      }
    }

  // --- Idle cloud: connection freshness + hot-target staleness ---
  } else if (isConnected && cloud && s.gcodeStateId == GCODE_IDLE) {
    bool connStaleIdle = s.lastUpdate > 0 && millis() - s.lastUpdate > connStaleMs;
    // Heater targets non-zero while gcode_state==IDLE strongly suggests cloud
    // dropped the IDLE->RUNNING delta. True idle has both targets at 0.
    // Real filament-change scenarios pushall back IDLE - safe (rate limited).
    bool hotIdle = connAlive && (s.nozzleTarget > 50.0f || s.bedTarget > 30.0f);
    if (connStaleIdle) {
      // Cloud broker connected but idle printer is unresponsive (powered off).
      MQTT_LOG("[%d] stale idle on cloud - clearing cached state", c.slotIndex);
      clearLiveMetrics(s);
      setPrinterGcodeStateCanonical(s, GCODE_UNKNOWN);
      compatWdtReset();
      if (requestPushall(c, PUSHALL_RECOVERY_IDLE))
        c.stalePushallSentMs = millis();
    } else if (hotIdle) {
      if (c.stalePushallSentMs == 0 && !cloudPushallThrottled && !recoveryCooldown) {
        MQTT_LOG("[%d] hot IDLE (nT=%.0f bT=%.0f) - sending recovery pushall",
                 c.slotIndex, s.nozzleTarget, s.bedTarget);
        compatWdtReset();
        if (requestPushall(c, PUSHALL_RECOVERY_IDLE_HOT))
          c.stalePushallSentMs = millis();
      }
    } else {
      if (c.stalePushallSentMs > 0) c.lastRecoveryResolvedMs = millis();
      c.stalePushallSentMs = 0;
    }

  // --- UNKNOWN on cloud: printer just came online ---
  // After initial pushall gets no response (printer off), state stays UNKNOWN.
  // When the printer powers on and starts sending partial updates, connAlive
  // becomes true but we have no full status.  Send a bootstrap pushall.
  // First attempt is exempt from cloudPushallThrottled (it's at most the 2nd
  // pushall ever - no error 49 risk).  Retries respect the 2-min throttle.
  } else if (isConnected && cloud && s.gcodeStateId == GCODE_UNKNOWN && connAlive) {
    bool firstAttempt = (c.stalePushallSentMs == 0);
    if (firstAttempt || !cloudPushallThrottled) {
      MQTT_LOG("[%d] UNKNOWN + data flowing - sending %s pushall",
               c.slotIndex, firstAttempt ? "bootstrap" : "retry");
      compatWdtReset();
      if (requestPushall(c, PUSHALL_RECOVERY_IDLE)) {
        c.stalePushallSentMs = millis();
#if HAS_HMS_UI
        // A cloud MQTT session is to Bambu's broker, so it survives the printer
        // power-cycling and the per-connection reset above never fires. This
        // bootstrap pushall carries the printer's standing codes, which would
        // otherwise all read as new. Re-open the window so they are re-adopted
        // as baseline. Deliberately only here: the mid-session recovery
        // pushalls (stale print data, FAILED-on-cloud) must NOT re-baseline or
        // they would swallow a live alert.
        c.hmsBaselineOpen = true;
        c.hmsBaselineSeal = true;
#endif
      }
    }

  // --- FAILED on cloud: cloud broker stops pushing state changes ---
  // After a print fails, Bambu cloud goes silent: starting a new print on
  // the printer (Studio/Handy) doesn't trigger a state push to subscribers.
  // Send a rare recovery pushall (~5 min spacing) so the device notices a
  // new print without the user having to open Bambu Handy to nudge cloud.
  // Also still gated by the 2-min global throttle as belt-and-braces.
  } else if (isConnected && cloud && s.gcodeStateId == GCODE_FAILED && connAlive) {
    bool retryDue = (c.stalePushallSentMs == 0) ||
                    (millis() - c.stalePushallSentMs > 300000);
    if (retryDue && !cloudPushallThrottled) {
      MQTT_LOG("[%d] FAILED on cloud - sending recovery pushall", c.slotIndex);
      compatWdtReset();
      if (requestPushall(c, PUSHALL_RECOVERY_FAILED))
        c.stalePushallSentMs = millis();
    }

  // --- Any other state ---
  } else if (s.gcodeStateId != GCODE_UNKNOWN) {
    c.stalePushallSentMs = 0;
  }
}

// ---------------------------------------------------------------------------
//  Public API
// ---------------------------------------------------------------------------
// True if the board RAM + experimental opt-ins permit this slot to run at all.
// This is the gate ONLY - it does NOT check whether the slot holds valid
// printer config, so callers that need cloud-userId self-heal (which runs
// precisely while the slot is not yet fully configured) can use it without the
// chicken-and-egg cloudUserId requirement baked into isPrinterConfigured().
static bool isPrinterSlotEnabled(uint8_t slot) {
  if (slot >= MAX_PRINTERS) return false;
#ifdef BOARD_LOW_RAM
  // Slot 1 only available when user opts into experimental 2-printer mode.
  if (slot > 0 && !dualPrinterUnsafe) return false;
#endif
#ifdef BOARD_HAS_PSRAM
  // Slots 2-3 (printers 3-4) only when user opts into experimental 4-printer
  // beta. PSRAM boards stay at 2 printers by default.
  if (slot > 1 && !quadPrinterBeta) return false;
#endif
  return true;
}

bool isPrinterConfigured(uint8_t slot) {
  if (!isPrinterSlotEnabled(slot)) return false;
  PrinterConfig& cfg = printers[slot].config;
  if (isCloudMode(cfg.mode))
    return strlen(cfg.serial) > 0 && strlen(cfg.cloudUserId) > 0;
  return strlen(cfg.ip) > 0 && strlen(cfg.serial) > 0;
}

bool isAnyPrinterConfigured() {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (isPrinterConfigured(i)) return true;
  }
  return false;
}

uint8_t getActiveConnCount() {
  uint8_t count = 0;
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (conns[i].active) count++;
  }
  return count;
}

// Cloud userId extraction for one slot. Checks the raw prerequisites
// (serial + cloud mode) instead of isPrinterConfigured(), which itself
// requires cloudUserId — this allows self-healing slots that have a token
// but are missing cloudUserId.
// userId extraction uses HTTPClient (TLS) — must complete before this
// slot's MQTT TLS session is opened.
static void extractCloudUserIdIfNeeded(uint8_t i) {
  // Respect the per-slot gates (low-RAM dualPrinterUnsafe / PSRAM quadPrinterBeta)
  // WITHOUT the cloudUserId requirement: a slot disabled by the experimental
  // opt-in must do no cloud work even if it holds stored/imported config, but a
  // gate-enabled slot still missing its cloudUserId must be allowed to self-heal.
  if (!isPrinterSlotEnabled(i)) return;
  PrinterConfig& cfg = printers[i].config;
  if (!isCloudMode(cfg.mode) || strlen(cfg.serial) == 0 || strlen(cfg.cloudUserId) > 0)
    return;
  Serial.printf("MQTT: [%d] cloud printer needs userId extraction\n", i);
  char tokenBuf[1200];
  if (loadCloudToken(tokenBuf, sizeof(tokenBuf))) {
    if (!cloudExtractUserId(tokenBuf, cfg.cloudUserId, sizeof(cfg.cloudUserId))) {
      Serial.printf("MQTT: [%d] JWT extract failed, trying API\n", i);
      cloudFetchUserId(tokenBuf, cfg.cloudUserId, sizeof(cfg.cloudUserId), cfg.region);
    }
    if (strlen(cfg.cloudUserId) > 0) {
      Serial.printf("MQTT: [%d] userId=%s\n", i, logId(cfg.cloudUserId));
      savePrinterConfig(i);
    }
  }
}

// Reset one connection slot + its BambuState, then arm it if configured.
static void initConnSlot(uint8_t i) {
  MqttConn& c = conns[i];
  c.slotIndex = i;
  memset(&c.diag, 0, sizeof(MqttDiag));
  c.lastReconnectAttempt = 0;
  c.lastPushallRequest = 0;
  c.pushallSeqId = 0;
  c.connectTime = 0;
  c.initialPushallSent = false;
  c.gotDataSinceConnect = false;
  c.consecutiveFails = 0;
  c.authRefusals = 0;
  c.retryDelayMs = 0;
  c.yielded = false;
  c.printerUnreachable = false;
  c.disconnectSince = 0;
  c.wasConnected = false;
  c.stalePushallSentMs = 0;
  c.lastRecoveryResolvedMs = 0;
#if HAS_HMS_UI
  c.hmsBaselineOpen = false;  // opened on successful subscribe
  c.hmsBaselineSeal = false;
#endif

  BambuState& s = printers[i].state;
  memset(&s, 0, sizeof(BambuState));
  s.lightState = -1;  // unknown until lights_report arrives (memset would read as "off")
  s.finishTimeLatched = true;  // see settings.cpp: only an observed print start arms it
  setPrinterGcodeStateCanonical(s, GCODE_UNKNOWN);

  if (isPrinterConfigured(i)) {
    c.active = true;
    PrinterConfig& cfg = printers[i].config;
    Serial.printf("MQTT: [%d] '%s' serial=%s mode=%s — ready\n",
                  i, cfg.name, logId(cfg.serial),
                  isCloudMode(cfg.mode) ? "CLOUD" : "LOCAL");
  } else {
    c.active = false;
    releaseClients(c);
    Serial.printf("MQTT: [%d] not configured, skipping\n", i);
  }
}

// Pending chamber-light command per slot: -1 none, 0 off, 1 on. Set by the web
// handler / automation hooks (main loop context) and drained in handleBambuMqtt()
// so the actual PubSubClient publish always runs on the MQTT context.
// Initialized to all -1 in initBambuMqtt() (static zero-init would mean "off").
static volatile int8_t g_lightCmdReq[MAX_ACTIVE_PRINTERS];

void initBambuMqtt() {
  Serial.println("MQTT: initBambuMqtt() — multi-printer");

  // Clean up any existing connections before reinitializing
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (conns[i].mqtt && conns[i].mqtt->connected()) {
      conns[i].mqtt->disconnect();
    }
    releaseClients(conns[i]);
    conns[i].active = false;
    g_lightCmdReq[i] = -1;  // no pending light command
  }

  // First: do all cloud API work (userId extraction) before any MQTT connects.
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    extractCloudUserIdIfNeeded(i);
  }

  // Initialize connection slots
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    initConnSlot(i);
  }
}

void initBambuMqttSlot(uint8_t slot) {
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  Serial.printf("MQTT: initBambuMqttSlot(%d)\n", slot);
  // Re-init only this slot: the other printer's connection and live
  // display state stay untouched.
  disconnectBambuMqtt(slot);
  extractCloudUserIdIfNeeded(slot);
  initConnSlot(slot);
}

static bool skipReconnectOnce = false;

// Set by other tasks (e.g. the Tasmota poll task) to request a cloud refresh.
// PubSubClient is single-threaded, so the actual publish is deferred to the
// MQTT task, which drains this in handleBambuMqtt().
static volatile bool g_extRefreshReq[MAX_ACTIVE_PRINTERS] = { false };

void deferMqttReconnect() { skipReconnectOnce = true; }

void handleBambuMqtt() {
  bool skip = skipReconnectOnce;
  skipReconnectOnce = false;
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!conns[i].active) continue;
    // When waking from sleep, skip reconnect attempts this iteration
    // so the display update is not blocked by TLS/TCP timeouts.
    // Already-connected sessions still get mqtt->loop().
    if (skip && !(conns[i].mqtt && conns[i].mqtt->connected())) continue;
    handleConn(conns[i]);
    // Drain a watt-triggered refresh raised by the Tasmota poll task. Must run
    // on this (MQTT) task because PubSubClient publish is not thread-safe.
    if (g_extRefreshReq[i]) {
      g_extRefreshReq[i] = false;
      requestCloudRefresh(i);
    }
    // Drain a pending chamber-light command. Only publish on a live connection;
    // otherwise keep the request so it fires once the slot reconnects.
    if (g_lightCmdReq[i] >= 0 && conns[i].mqtt && conns[i].mqtt->connected()) {
      bool on = (g_lightCmdReq[i] == 1);
      g_lightCmdReq[i] = -1;
      sendLightCtrl(conns[i], on);
    }
  }
}

static void resetSlotBackoff(uint8_t slot) {
  MqttConn& c = conns[slot];
  c.consecutiveFails = 0;
  // Waking the screen again and again must not hammer the cloud broker.
  const unsigned long since = millis() - c.diag.lastAttemptMs;
  if (isCloudMode(printers[slot].config.mode) && c.diag.lastAttemptMs && since < BAMBU_CLOUD_RETRY_BASE_MS) {
    c.lastReconnectAttempt = c.diag.lastAttemptMs;
    c.retryDelayMs = BAMBU_CLOUD_RETRY_BASE_MS;
    return;
  }
  c.lastReconnectAttempt = 0;  // force immediate retry
  c.retryDelayMs = 0;
}

void mqttMakeRoom() {
  // Dead sessions go first, one with a running print last, and only as many as needed.
  for (uint8_t pass = 0; pass < 3; pass++) {
    for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
      if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= BAMBU_TLS_FREE_BLOCK) return;
      MqttConn& c = conns[i];
      if (!c.active || !c.tls) continue;
      const bool live = c.mqtt && c.mqtt->connected();
      if (pass != (!live ? 0 : printers[i].state.printing ? 2 : 1)) continue;
      MQTT_LOG("[%d] released to make room for a cloud request (live=%d)", i, live);
      if (live) {
        // Our own doing, not a failure: straight back, the printer's state stays.
        // A session that was down already keeps its wait and its failure count.
        c.mqtt->disconnect();
        c.wasConnected = false;
        c.yielded = true;
      }
      releaseClients(c);
    }
  }
}

void mqttTokenChanged() {
  // Every cloud slot shares the token.
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    if (!isCloudMode(printers[i].config.mode)) continue;
    conns[i].authRefusals = 0;
    resetSlotBackoff(i);
  }
}

void resetMqttBackoff() {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    // Waking the screen does not bring a dead token back to life.
    if (conns[i].authRefusals >= BAMBU_CLOUD_REFUSED_MAX && isCloudMode(printers[i].config.mode)) continue;
    resetSlotBackoff(i);
  }
  Serial.println("MQTT: backoff reset");
}

void requestCloudRefresh(uint8_t slot) {
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  MqttConn& c = conns[slot];
  PrinterConfig& cfg = printers[slot].config;
  BambuState& s = printers[slot].state;
  if (!isCloudMode(cfg.mode)) return;
  if (!c.mqtt || !c.mqtt->connected()) return;
  // Manual refresh is the user's explicit escape hatch for any non-printing
  // cloud state where the broker may have gone silent: UNKNOWN (printer just
  // online), FAILED (cloud stops pushing after failed print), FINISH (cloud
  // can drop state delta when keep-print-screen leaves us cached as FINISH),
  // IDLE. Never disturb an active print - the live stream is already flowing.
  if (s.printing) return;
  // Debounce: at most once per 5 seconds. Intentionally exempt from the
  // 2-min cloud recovery throttle because this is user-initiated.
  static unsigned long lastRefreshMs = 0;
  if (lastRefreshMs > 0 && millis() - lastRefreshMs < 5000) return;
  lastRefreshMs = millis();
  MQTT_LOG("[%d] manual cloud refresh (pushall)", c.slotIndex);
  compatWdtReset();
  requestPushall(c, PUSHALL_MANUAL);
}

void requestCloudRefreshFromTask(uint8_t slot) {
  // Thread-safe: only raises a flag. The MQTT task does the actual publish in
  // handleBambuMqtt(). A single-byte volatile write is atomic on ESP32; a race
  // with the drain just costs at most one extra refresh next loop.
  if (slot < MAX_ACTIVE_PRINTERS) g_extRefreshReq[slot] = true;
}

void requestLightCommand(uint8_t slot, bool on) {
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  g_lightCmdReq[slot] = on ? 1 : 0;
  // Turning the light on (manual or print-start) cancels any pending auto-off.
  if (on) printers[slot].state.lightOffDueMs = 0;
}

void disconnectBambuMqtt() {
  for (uint8_t i = 0; i < MAX_ACTIVE_PRINTERS; i++) {
    disconnectBambuMqtt(i);
  }
}

void disconnectBambuMqtt(uint8_t slot) {
  if (slot >= MAX_ACTIVE_PRINTERS) return;
  MqttConn& c = conns[slot];
  if (c.mqtt && c.mqtt->connected()) {
    c.mqtt->disconnect();
  }
  releaseClients(c);
  c.active = false;
  printers[slot].state.connected = false;
}
