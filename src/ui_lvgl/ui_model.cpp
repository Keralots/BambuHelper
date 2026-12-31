#include "config.h"
#if HAS_UI_LVGL

#include "ui_model_fill.h"
#include <Arduino.h>
#include <WiFi.h>
#include <math.h>
#include <algorithm>
#include "bambu_mqtt.h"
#include "bambu_state.h"
#include "clock_mode.h"
#include "coproc_update.h"
#include "display_gauges.h"
#include "display_ui.h"
#include "hms_lookup.h"
#include "portal_auth.h"
#include "settings.h"
#include "tasmota.h"
#include "web_server.h"
#include "wifi_manager.h"

static uint32_t rgb888(uint16_t c) {
  const uint32_t r = c >> 11 & 31, g = c >> 5 & 63, b = c & 31;
  return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

static uint32_t over(uint32_t a, uint32_t b, int pct) {
  uint32_t out = 0;
  for (int s = 0; s <= 16; s += 8)
    out |= (((a >> s & 0xFF) * pct + (b >> s & 0xFF) * (100 - pct)) / 100) << s;
  return out;
}

// --- Temperature history, one ring per printer slot -------------------------
static const uint32_t SAMPLE_MS = 10000;
struct History {
  int16_t  v[3][UI_HISTORY];
  uint16_t head;            // next slot to write
  uint32_t gen;             // 0 = never written
};
static History* s_hist = nullptr;   // MAX_PRINTERS entries in PSRAM

void uiModelSample() {
  static uint32_t last = 0;
  if (last && millis() - last < SAMPLE_MS) return;
  last = millis();
  if (!s_hist) {
    s_hist = (History*)heap_caps_calloc(MAX_PRINTERS, sizeof(History), MALLOC_CAP_SPIRAM);
    if (!s_hist) return;
    for (int p = 0; p < MAX_PRINTERS; p++)
      for (auto& line : s_hist[p].v)
        for (int16_t& x : line) x = UI_NO_SAMPLE;
  }
  for (int p = 0; p < MAX_PRINTERS; p++) {
    History& h = s_hist[p];
    const BambuState& s = printers[p].state;
    const bool live = s.connected && s.lastPrintDataMs;
    if (!live && !h.gen) continue;
    const float noz = s.dualNozzle ? s.nozzleTempN[s.activeNozzle ? 1 : 0] : s.nozzleTemp;
    const float now[3] = {noz, s.bedTemp, s.chamberTemp};
    for (int i = 0; i < 3; i++)
      h.v[i][h.head] = live && !(i == 2 && (now[i] <= 0 || !hasChamberSensor(printers[p].config.serial))) ? (int16_t)lroundf(now[i]) : UI_NO_SAMPLE;
    h.head = (h.head + 1) % UI_HISTORY;
    h.gen++;
  }
}

// --- Gauges -----------------------------------------------------------------
static void put(UiGauge& g, float frac, uint32_t color, uint32_t label, uint32_t value, const char* name) {
  g.used = true;
  g.frac = frac;
  g.arc = color;
  g.labelColor = label;
  g.valueColor = value;
  strlcpy(g.label, name, sizeof(g.label));
}

static void temp(UiGauge& g, float cur, float target, float scale, const GaugeColors& c, const char* name) {
  const bool warn = tempOverWarn(cur, scale);
  const uint32_t wc = rgb888(dispSettings.warnColor);
  put(g, scale > 0 ? cur / scale : 0, warn ? wc : rgb888(c.arc), rgb888(c.label), warn ? wc : rgb888(c.value), name);
  snprintf(g.value, sizeof(g.value), "%.0f", cur);
  if (target > 0.5f) snprintf(g.sub, sizeof(g.sub), "/%.0f", target);
}

static void fan(UiGauge& g, uint8_t pct, const GaugeColors& c, const char* name) {
  put(g, pct / 100.0f, rgb888(c.arc), rgb888(c.label), rgb888(c.value), name);
  snprintf(g.value, sizeof(g.value), "%u", pct);
}

static void duration(uint16_t min, char* out, size_t n) {
  if (min >= 60) snprintf(out, n, "%uh %um", min / 60, min % 60);
  else snprintf(out, n, "%um", min);
}

static void clockText(time_t t, char* out, size_t n) {
  struct tm e;
  localtime_r(&t, &e);
  if (netSettings.use24h) snprintf(out, n, "%02d:%02d", e.tm_hour, e.tm_min);
  else snprintf(out, n, "%d:%02d", e.tm_hour % 12 ? e.tm_hour % 12 : 12, e.tm_min);
}

static void fillGauge(UiGauge& g, uint8_t type, const BambuState& s, uint8_t slot, const UiModel& m) {
  const DisplaySettings& d = dispSettings;
  switch (type) {
    case GAUGE_PROGRESS:
      put(g, s.progress / 100.0f, rgb888(d.progress.arc), rgb888(d.progress.label), rgb888(d.progress.value),
          gaugeLabelOr(gaugeLabels.progress, "Progress"));
      snprintf(g.value, sizeof(g.value), "%u%%", s.progress);
      if (s.remainingMinutes) duration(s.remainingMinutes, g.sub, sizeof(g.sub));
      return;
    case GAUGE_NOZZLE:       temp(g, s.nozzleTemp, s.nozzleTarget, d.nozzleScaleMax, d.nozzle, nozzleLabel(s)); return;
    case GAUGE_NOZZLE_RIGHT: temp(g, s.nozzleTempN[0], s.nozzleTargetN[0], d.nozzleScaleMax, d.nozzle, nozzleSideLabel('R')); return;
    case GAUGE_NOZZLE_LEFT:  temp(g, s.nozzleTempN[1], s.nozzleTargetN[1], d.nozzleScaleMax, d.nozzle, nozzleSideLabel('L')); return;
    case GAUGE_BED:          temp(g, s.bedTemp, s.bedTarget, d.bedScaleMax, d.bed, gaugeLabelOr(gaugeLabels.bed, "Bed")); return;
    case GAUGE_CHAMBER_TEMP:
      if (!m.chamber) return;
      temp(g, s.chamberTemp, 0, d.chamberScaleMax, d.chamberTemp, gaugeLabelOr(gaugeLabels.chamberTemp, "Chamber")); return;
    case GAUGE_PART_FAN:     fan(g, s.coolingFanPct, d.partFan, gaugeLabelOr(gaugeLabels.partFan, "Part")); return;
    case GAUGE_AUX_FAN:      fan(g, s.auxFanPct, d.auxFan, gaugeLabelOr(gaugeLabels.auxFan, s.airductFuncs & 1u << 6 ? "L.Aux" : "Aux")); return;
    case GAUGE_AUX_FAN_RIGHT: fan(g, s.auxFanRightPct, d.auxFanRight, gaugeLabelOr(gaugeLabels.auxFanRight, "R.Aux")); return;
    case GAUGE_CHAMBER_FAN:  fan(g, s.chamberFanPct, d.chamberFan, gaugeLabelOr(gaugeLabels.chamberFan, chamberFanDefaultLabel(s))); return;
    case GAUGE_EXHAUST_FAN:  fan(g, s.exhaustFanPct, d.exhaustFan, gaugeLabelOr(gaugeLabels.exhaustFan, "Exhaust")); return;
    case GAUGE_HEATBREAK:    fan(g, s.heatbreakFanPct, d.heatbreak, gaugeLabelOr(gaugeLabels.heatbreak, "HBreak")); return;
    case GAUGE_PLATE:        // layers, unless the picture has no panel of its own
      g.plate = true;
      // fall through
    case GAUGE_LAYER:
      put(g, s.totalLayers ? (float)s.layerNum / s.totalLayers : 0, rgb888(d.layer.arc), rgb888(d.layer.label),
          rgb888(d.layer.value), gaugeLabelOr(gaugeLabels.layer, "Layer"));
      snprintf(g.value, sizeof(g.value), "%u", s.layerNum);
      if (s.totalLayers) snprintf(g.sub, sizeof(g.sub), "/%u", s.totalLayers);
      return;
    case GAUGE_POWER: {
      const bool on = tasmotaIsActiveForSlot(slot);
      const float w = on ? tasmotaGetWattsForSlot(slot) : 0;
      put(g, d.powerScaleW ? w / d.powerScaleW : 0, rgb888(d.power.arc), on ? rgb888(d.power.label) : m.dim,
          rgb888(d.power.value), gaugeLabelOr(gaugeLabels.power, "Power"));
      if (!on) strlcpy(g.value, "--", sizeof(g.value));
      else if (w >= 1000) snprintf(g.value, sizeof(g.value), "%.1f", w / 1000);
      else snprintf(g.value, sizeof(g.value), "%.0f", w);
      if (on) strlcpy(g.sub, w >= 1000 ? "kW" : "W", sizeof(g.sub));
      return;
    }
    case GAUGE_CLOCK: {
      const time_t t = time(nullptr);
      if (t < (time_t)NTP_SYNCED_EPOCH) return;
      put(g, 0, m.track, rgb888(d.clockDateColor), rgb888(d.clockTimeColor), gaugeLabelOr(gaugeLabels.clock, "Clock"));
      clockText(t, g.value, sizeof(g.value));
      return;
    }
    default: break;
  }
  // AMS tiles: the units have cards of their own, so only the readings remain.
  char name[64];
  if (type >= GAUGE_AMS_FILAMENT_1 && type <= GAUGE_AMS_FILAMENT_4) type = type - GAUGE_AMS_FILAMENT_1 + GAUGE_AMS_HUM_1;
  if (type >= GAUGE_AMS_BARS_1 && type <= GAUGE_AMS_BARS_4) type = type - GAUGE_AMS_BARS_1 + GAUGE_AMS_HUM_1;
  if (type >= GAUGE_AMS_HUM_1 && type <= GAUGE_AMS_HUM_4) {
    const AmsUnit& u = s.ams.units[type - GAUGE_AMS_HUM_1];
    const uint32_t c = rgb888(amsHumidityColor(u.humidityRaw, u.humidity, u.present));
    formatAmsNumberLabel(name, sizeof(name), type - GAUGE_AMS_HUM_1);
    put(g, u.present ? u.humidityRaw / 100.0f : 0, c, c, m.text, name);
    if (u.present) snprintf(g.value, sizeof(g.value), "%u%%", u.humidityRaw);
    else strlcpy(g.value, "--", sizeof(g.value));
  } else if (type >= GAUGE_AMS_TEMP_1 && type <= GAUGE_AMS_TEMP_4) {
    const AmsUnit& u = s.ams.units[type - GAUGE_AMS_TEMP_1];
    formatAmsNumberLabel(name, sizeof(name), type - GAUGE_AMS_TEMP_1);
    temp(g, u.present ? u.temp : 0, 0, d.chamberScaleMax, d.chamberTemp, name);
  }
}

// --- AMS --------------------------------------------------------------------
static void fillTray(UiTray& o, const AmsTray& t) {
  o.present = t.present;
  if (!t.present) return;
  o.color = rgb888(t.colorRgb565);
  o.remain = t.remain;
  strlcpy(o.type, t.type, sizeof(o.type));
  if (t.remain < 0) strlcpy(o.left, "?", sizeof(o.left));
  else if (dispSettings.amsGrams && t.weightG) snprintf(o.left, sizeof(o.left), "%ug", (unsigned)t.weightG * t.remain / 100);
  else snprintf(o.left, sizeof(o.left), "%d%%", t.remain);
}

static uint8_t fillAms(UiAms* out, const AmsState& a) {
  const char* base = gaugeLabelOr(gaugeLabels.amsBase, "AMS");
  int hts = 0, ht = 0;
  uint8_t count = 0;
  for (int i = 0; i < a.unitCount && i < AMS_MAX_UNITS; i++) hts += a.units[i].id >= 128;
  for (int i = 0; i < a.unitCount && i < AMS_MAX_UNITS && count < UI_AMS_UNITS; i++) {
    const AmsUnit& u = a.units[i];
    if (!u.present || u.trayBase) continue;      // later groups of a split unit join its first
    UiAms& o = out[count++];
    int groups = 1;
    while (i + groups < a.unitCount && i + groups < AMS_MAX_UNITS && a.units[i + groups].present &&
           a.units[i + groups].id == u.id && a.units[i + groups].trayBase) groups++;
    if (u.id >= 128) {
      ht++;
      if (hts > 1) snprintf(o.title, sizeof(o.title), "%s HT %d", base, ht);
      else snprintf(o.title, sizeof(o.title), "%s HT", base);
    } else if (u.id == 32) {
      snprintf(o.title, sizeof(o.title), "%s 3H", base);
    } else if (groups > 1 || u.id >= 26) {
      strlcpy(o.title, base, sizeof(o.title));
    } else {
      snprintf(o.title, sizeof(o.title), "%s %c", base, 'A' + u.id);
    }
    utf8TrimPartial(o.title);
    // A split unit has a heated zone (0) for drying and an ambient one with most slots.
    const AmsUnit* air = &u;
    const AmsUnit* heat = nullptr;
    int trays = 0;
    for (int g = 0; g < groups; g++) {
      const AmsUnit& x = a.units[i + g];
      if (x.zone != 0 && air->zone == 0) air = &x;
      if (x.dryRemainMin > 0) heat = &x;
      trays += x.trayCount;
    }
    if (air->humidityRaw >= 1 && air->humidityRaw <= 100) snprintf(o.humidity, sizeof(o.humidity), "%u%%", air->humidityRaw);
    o.humidityColor = rgb888(amsHumidityColor(air->humidityRaw, air->humidity, true));
    if (air->temp > 0) snprintf(o.temp, sizeof(o.temp), "%.0f\xC2\xB0", air->temp);
    o.drying = heat != nullptr;
    if (heat) {
      duration(heat->dryRemainMin, o.dryLeft, sizeof(o.dryLeft));
      o.dryRemain = heat->dryRemainMin;
      o.dryTotal = heat->dryTotalMin;
      o.dryTemp = heat->temp;
      const size_t n = strlen(o.dryLeft);
      if (heat != air && heat->temp > 0) snprintf(o.dryLeft + n, sizeof(o.dryLeft) - n, " \xC2\xB7 %.0f\xC2\xB0", heat->temp);
    }
    o.trays = groups > 1 ? (trays > UI_TRAYS ? UI_TRAYS : trays) : u.trayCount == 1 ? 1 : AMS_TRAYS_PER_UNIT;
    o.active = -1;
    if (i < AMS_TRAY_UNITS) {
      for (int t = 0; t < o.trays && i * AMS_TRAYS_PER_UNIT + t < AMS_MAX_TRAYS; t++) {
        fillTray(o.tray[t], a.trays[i * AMS_TRAYS_PER_UNIT + t]);
        o.tray[t].drying = heat && (u.dryMask >> t & 1);
      }
      const int act = a.activeTray - i * AMS_TRAYS_PER_UNIT;
      if (a.activeTray < AMS_MAX_TRAYS && act >= 0 && act < o.trays) o.active = act;
    } else if (a.activeTray == AMS_TRAY_OVERFLOW && a.ovUnitId == u.id && a.ovTrayId < UI_TRAYS) {
      fillTray(o.tray[a.ovTrayId], a.ovTray);
      o.active = a.ovTrayId;
    }
  }
  return count;
}

static void feeding(UiModel& m, const AmsState& a) {
  const AmsTray* t = nullptr;
  if (a.present && a.activeTray < AMS_MAX_TRAYS) t = &a.trays[a.activeTray];
  else if (a.activeTray == AMS_TRAY_OVERFLOW) t = &a.ovTray;
  if (t && t->present) {
    strlcpy(m.filament, t->type, sizeof(m.filament));
    m.filamentColor = rgb888(t->colorRgb565);
  } else if (a.vtPresent && a.activeTray == 254) {
    strlcpy(m.filament, a.vtType, sizeof(m.filament));
    m.filamentColor = rgb888(a.vtColorRgb565);
  }
}

// --- Whole model ------------------------------------------------------------
static void infoLine(UiModel& m, const BambuState& s) {
  m.infoColor = rgb888(dispSettings.etaColor);
  if (s.gcodeStateId == GCODE_PAUSE) {
    strlcpy(m.info, "PAUSED", sizeof(m.info));
    m.infoColor = rgb888(CLR_YELLOW);
  } else if (printerWasCanceled(s)) {
    strlcpy(m.info, "CANCELED", sizeof(m.info));
    m.infoColor = rgb888(CLR_YELLOW);
  } else if (s.gcodeStateId == GCODE_FAILED) {
    strlcpy(m.info, "ERROR!", sizeof(m.info));
    m.infoColor = rgb888(CLR_RED);
  } else if (const char* stage = runningStageLabel(s)) {
    strlcpy(m.info, stage, sizeof(m.info));
    m.infoColor = rgb888(dispSettings.statusOkColor);
  } else if (s.remainingMinutes) {
    // Room for both forms here, whatever the small screens are set to.
    formatEtaLine(s.remainingMinutes, /*mode=*/2, /*labelRemaining=*/false, 0, m.info, sizeof(m.info));
    static const char DOT[] = " \xC2\xB7 ";
    char* cut = strstr(m.info, DOT);        // no clock yet = duration only
    char* d = cut ? cut + sizeof(DOT) - 1 : m.info;
    duration(s.remainingMinutes, d, sizeof(m.info) - (d - m.info));
  } else {
    strlcpy(m.info, "ETA: ---", sizeof(m.info));
    m.infoColor = m.dim;
  }
}

// What a printer that is not printing is up to.
static void restingState(const BambuState& s, char* out, size_t n, uint32_t* color) {
  *color = rgb888(dispSettings.statusOkColor);
  uint16_t dry = 0;
  for (int i = 0; i < s.ams.unitCount && i < AMS_MAX_UNITS; i++) dry = std::max(dry, s.ams.units[i].dryRemainMin);
  char b[16];
  if (!s.connected) {
    strlcpy(out, "Offline", n);
    *color = rgb888(dispSettings.textDimColor);
  } else if (printerWasCanceled(s)) {
    strlcpy(out, "Canceled", n);
    *color = rgb888(CLR_YELLOW);
  } else if (s.gcodeStateId == GCODE_FAILED) {
    strlcpy(out, "Error", n);
    *color = rgb888(CLR_RED);
  } else if (dry) {
    duration(dry, b, sizeof(b));
    snprintf(out, n, "Drying \xC2\xB7 %s", b);
    *color = 0xFFB020;
  } else if (s.gcodeStateId == GCODE_FINISH) {
    if (formatFinishClock(b, sizeof(b), s)) snprintf(out, n, "Finished at %s", b);
    else strlcpy(out, "Print complete", n);
  } else {
    strlcpy(out, "Ready", n);
  }
}

static bool wallClock(char* t, size_t tn, char* ampm, size_t an, char* date, size_t dn) {
  const time_t now = time(nullptr);
  if (now < (time_t)NTP_SYNCED_EPOCH) return false;
  struct tm e;
  localtime_r(&now, &e);
  clockText(now, t, tn);
  if (!netSettings.use24h) strlcpy(ampm, e.tm_hour < 12 ? "AM" : "PM", an);
  clockDateText(e, date, dn);
  return true;
}

static void readyPart(UiModel& m, const BambuState& s) {
  wallClock(m.clock, sizeof(m.clock), m.ampm, sizeof(m.ampm), m.date, sizeof(m.date));
  restingState(s, m.info, sizeof(m.info), &m.infoColor);
}

static void donePart(UiModel& m, const BambuState& s, uint8_t slot) {
  strlcpy(m.headline, "Print complete!", sizeof(m.headline));
  m.headlineColor = rgb888(dispSettings.finishColor);
  char at[16];
  size_t n = 0;
  if (formatFinishClock(at, sizeof(at), s)) n = snprintf(m.details, sizeof(m.details), "Finished at %s", at);
  if (s.totalLayers && n < sizeof(m.details))
    n += snprintf(m.details + n, sizeof(m.details) - n, "%s%u layers", n ? " \xC2\xB7 " : "", s.totalLayers);
  const float kwh = tasmotaGetPrintKwhUsedForSlot(slot);
  if (kwh > 0 && n < sizeof(m.details)) snprintf(m.details + n, sizeof(m.details) - n, "%s%.2f kWh", n ? " \xC2\xB7 " : "", kwh);
}

// Every unit that dries, from the AMS cards already filled in.
static void dryPart(UiModel& m, const BambuState& s) {
  const time_t now = time(nullptr);
  uint16_t first = UINT16_MAX;
  for (int i = 0; i < m.amsCount; i++) {
    const UiAms& a = m.ams[i];
    if (!a.drying) continue;
    UiDryUnit& u = m.dry[m.dryCount++];
    strlcpy(u.title, a.title, sizeof(u.title));
    duration(a.dryRemain, u.left, sizeof(u.left));
    if (now >= (time_t)NTP_SYNCED_EPOCH) {
      const time_t end = now + a.dryRemain * 60;
      struct tm today, e;
      localtime_r(&now, &today);
      localtime_r(&end, &e);
      char t[8];
      clockText(end, t, sizeof(t));
      snprintf(u.at, sizeof(u.at), "Ends %s%s%s", t, netSettings.use24h ? "" : e.tm_hour < 12 ? " AM" : " PM",
               e.tm_yday != today.tm_yday ? " tomorrow" : "");
    }
    if (a.dryTemp > 0) snprintf(u.temp, sizeof(u.temp), "%.0f\xC2\xB0""C", a.dryTemp);
    strlcpy(u.humidity, a.humidity, sizeof(u.humidity));
    u.humidityColor = a.humidityColor;
    const bool known = a.dryTotal && a.dryRemain <= a.dryTotal;
    u.progress = known ? 1.0f - (float)a.dryRemain / a.dryTotal : -1;
    if (known) {
      char t[12];
      if (a.dryTotal % 60) duration(a.dryTotal, t, sizeof(t));
      else snprintf(t, sizeof(t), "%uh", a.dryTotal / 60);
      snprintf(u.total, sizeof(u.total), "of %s", t);
    }
    if (a.dryRemain < first) {
      first = a.dryRemain;
      m.dryProgress = known ? u.progress : 0;
    }
  }
  if (m.dryCount == 1) strlcpy(m.info, m.dry[0].at, sizeof(m.info));
  m.infoColor = m.progressColor = m.stateColor = 0xFFB020;
  strlcpy(m.state, "DRYING", sizeof(m.state));
  char date[40];
  wallClock(m.clock, sizeof(m.clock), m.ampm, sizeof(m.ampm), date, sizeof(date));
  if (s.gcodeStateId == GCODE_PAUSE) snprintf(m.resting, sizeof(m.resting), "Paused at %u%%", s.progress);
  else if (s.printing) snprintf(m.resting, sizeof(m.resting), "Printing %u%%", s.progress);
  else strlcpy(m.resting, printerWasCanceled(s) ? "Print canceled" : s.gcodeStateId == GCODE_FAILED ? "Print failed"
                        : s.gcodeStateId == GCODE_FINISH ? "Print complete" : "Printer idle", sizeof(m.resting));
}

void uiModelFill(UiModel& m, uint8_t slot, UiMode mode) {
  memset(&m, 0, sizeof(m));
  m.mode = mode;
  const PrinterSlot& p = printers[slot];
  const BambuState& s = p.state;
  const DisplaySettings& d = dispSettings;
  m.chamber = hasChamberSensor(p.config.serial);

  m.bg = rgb888(d.bgColor);
  m.track = rgb888(d.trackColor);
  m.panel = over(0x93C8F3, m.bg, 11);       // a cool lift over any background
  m.text = rgb888(d.textColor);
  m.dim = rgb888(d.textDimColor);
  m.accent = rgb888(d.statusOkColor);

  strlcpy(m.printer, p.config.name[0] ? p.config.name : "Printer", sizeof(m.printer));
  utf8TrimPartial(m.printer);
  m.printerColor = rgb888(d.printerNameColor);
  strlcpy(m.job, jobDisplayName(s), sizeof(m.job));
  utf8TrimPartial(m.job);
  strlcpy(m.state, stateBadgeText(s), sizeof(m.state));
  m.stateColor = rgb888(stateBadgeColor(s));
  for (uint8_t i = 0; i < MAX_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    if (i == slot) m.printerIndex = m.printerCount;
    m.printerCount++;
  }

  m.progress = s.progress > 100 ? 1.0f : s.progress / 100.0f;
  m.progressColor = rgb888(d.progressBarColor);
  if (mode == UI_PRINT) {
    for (int i = 0; i < UI_GAUGES; i++) fillGauge(m.gauge[i], p.config.gaugeSlots[i], s, slot, m);
    infoLine(m, s);
  } else if (mode != UI_DRY) {
    // The two tiles picked for these screens, and the chamber where it is known.
    const uint8_t* pick = p.config.idleSlots;
    fillGauge(m.gauge[3], pick[0], s, slot, m);
    fillGauge(m.gauge[4], pick[1], s, slot, m);
    if (s.chamberTemp > 0 && pick[0] != GAUGE_CHAMBER_TEMP && pick[1] != GAUGE_CHAMBER_TEMP)
      fillGauge(m.gauge[5], GAUGE_CHAMBER_TEMP, s, slot, m);
    if (mode == UI_READY) {
      readyPart(m, s);
      m.progress = 0;
      m.job[0] = 0;
    } else {
      donePart(m, s, slot);
      m.progress = 1;
      m.progressColor = rgb888(d.finishColor);
    }
  }
  if (s.ams.present) m.amsCount = fillAms(m.ams, s.ams);
  if (mode == UI_DRY) dryPart(m, s);
  feeding(m, s.ams);

  m.layer = s.layerNum;
  m.layers = s.totalLayers;
  if (tasmotaIsActiveForSlot(slot)) snprintf(m.power, sizeof(m.power), "%.0f W", tasmotaGetWattsForSlot(slot));
  if (s.doorSensorPresent) {
    snprintf(m.door, sizeof(m.door), "%s %s", gaugeLabelOr(gaugeLabels.door, "Door"), s.doorOpen ? "open" : "closed");
    utf8TrimPartial(m.door);
    m.doorColor = rgb888(s.doorOpen ? d.doorOpenColor : d.doorClosedColor);
  }
  static const char* const SPEED[5] = {"", "Silent", "Standard", "Sport", "Ludicrous"};
  if (s.speedLevel < 5 && (mode != UI_DRY || s.printing)) strlcpy(m.speed, SPEED[s.speedLevel], sizeof(m.speed));
  m.speedColor = rgb888(speedLevelColor(s.speedLevel));
  m.rssi = s.wifiSignal;

  const ErrorBadge b = errorBadgeFor(s);
  if (b.active) {
    char label[32];
    uint16_t c = CLR_RED;
    hmsEntryLines(b.attr, b.code, label, sizeof(label), m.alertCode, sizeof(m.alertCode), &c);
    const char* t = b.attr ? hmsLookupText(p.config.serial, b.attr, b.code) : printErrorLookupText(p.config.serial, b.code);
    strlcpy(m.alert, t ? t : label, sizeof(m.alert));      // no sentence: at least the module
    utf8TrimPartial(m.alert);
    m.alertColor = rgb888(c);
  }

  m.chartFirst = d.uiPanel == 1;
  m.easing = d.gaugeSmoothing;
  const bool busy = mode == UI_DRY || (mode == UI_PRINT && s.printing);
  m.shimmer = d.animatedBar && busy;
  m.gaugeShine = d.gaugeShine && busy;
  m.tempMax = d.nozzleScaleMax ? d.nozzleScaleMax : GAUGE_NOZZLE_SCALE_DEFAULT;
  m.historyColor[0] = rgb888(d.nozzle.arc);
  m.historyColor[1] = rgb888(d.bed.arc);
  m.historyColor[2] = rgb888(d.chamberTemp.arc);
  if (m.historyColor[2] == m.historyColor[1]) m.historyColor[2] = m.dim;   // bed and chamber share a default
  for (auto& line : m.history) for (int16_t& x : line) x = UI_NO_SAMPLE;
  if (s_hist && s_hist[slot].gen) {
    const History& h = s_hist[slot];
    for (int i = 0; i < 3; i++)
      for (int k = 0; k < UI_HISTORY; k++) m.history[i][k] = h.v[i][(h.head + k) % UI_HISTORY];
    m.historyGen = h.gen * MAX_PRINTERS + slot + 1;   // another printer = another curve
  }
}

void uiErrorsFill(UiErrors& m, uint8_t slot) {
  memset(&m, 0, sizeof(m));
  const PrinterSlot& p = printers[slot];
  const BambuState& s = p.state;
  m.bg = rgb888(dispSettings.bgColor);
  m.panel = over(0x93C8F3, m.bg, 11);
  m.button = over(0x93C8F3, m.bg, 28);
  m.text = rgb888(dispSettings.textColor);
  m.dim = rgb888(dispSettings.textDimColor);
  strlcpy(m.printer, p.config.name[0] ? p.config.name : "Printer", sizeof(m.printer));
  utf8TrimPartial(m.printer);
  if (WiFi.status() == WL_CONNECTED) snprintf(m.url, sizeof(m.url), "http://%s/#errors", WiFi.localIP().toString().c_str());
  auto add = [&](uint32_t attr, uint32_t code) {
    if (m.count >= UI_ERRORS) return;
    UiError& e = m.item[m.count++];
    uint16_t c = CLR_RED;
    hmsEntryLines(attr, code, e.label, sizeof(e.label), e.code, sizeof(e.code), &c);
    e.color = rgb888(c);
    e.text = hmsEntryText(p.config.serial, attr, code);
  };
  if (s.printError) add(0, s.printError);
  for (int i = 0; i < s.hmsCount; i++) add(s.hms[i].attr, s.hms[i].code);
  if (s.hmsTotal > s.hmsCount) m.more = s.hmsTotal - s.hmsCount;
}

void uiClockFill(UiClock& m) {
  memset(&m, 0, sizeof(m));
  const DisplaySettings& d = dispSettings;
  m.bg = rgb888(d.bgColor);
  m.panel = over(0x93C8F3, m.bg, 11);
  m.track = rgb888(d.trackColor);
  m.text = rgb888(d.textColor);
  m.dim = rgb888(d.textDimColor);
  m.timeColor = rgb888(d.clockTimeColor);
  m.dateColor = rgb888(d.clockDateColor);
  if (!wallClock(m.time, sizeof(m.time), m.ampm, sizeof(m.ampm), m.date, sizeof(m.date))) strlcpy(m.date, "Waiting for the time...", sizeof(m.date));
  if (d.hideClockDate) m.date[0] = 0;
  if (!d.showClockInfo) return;
  for (uint8_t i = 0; i < MAX_PRINTERS && m.count < UI_CLOCK_PRINTERS; i++) {
    if (!isPrinterConfigured(i)) continue;
    const BambuState& s = printers[i].state;
    UiClockPrinter& p = m.printer[m.count++];
    strlcpy(p.name, printers[i].config.name[0] ? printers[i].config.name : "Printer", sizeof(p.name));
    utf8TrimPartial(p.name);
    p.printing = s.connected && isPrintingGcodeState(s.gcodeStateId);
    if (tasmotaPrinterOffForSlot(i)) {
      p.printing = false;
      strlcpy(p.state, "Off", sizeof(p.state));
      p.stateColor = m.dim;
    } else if (p.printing) {
      const char* word = s.gcodeStateId == GCODE_PAUSE ? "Paused" : s.gcodeStateId == GCODE_PREPARE ? "Preparing" : "Printing";
      snprintf(p.state, sizeof(p.state), "%s \xC2\xB7 %u%%", errorBadgeActive(s) ? "Error" : word, s.progress);
      p.stateColor = rgb888(stateBadgeColor(s));
      p.progress = s.progress > 100 ? 1.0f : s.progress / 100.0f;
      if (s.remainingMinutes) duration(s.remainingMinutes, p.left, sizeof(p.left));
    } else {
      restingState(s, p.state, sizeof(p.state), &p.stateColor);
    }
  }
}

// --- Messages ---------------------------------------------------------------
static void lineOf(UiMessage& m, const char* t, uint32_t color) {
  for (int i = 0; i < UI_MESSAGE_LINES; i++) {
    if (m.line[i][0]) continue;
    strlcpy(m.line[i], t, sizeof(m.line[i]));
    utf8TrimPartial(m.line[i]);
    m.lineColor[i] = color;
    return;
  }
}

static const char* nameOf(const PrinterConfig& c) { return c.name[0] ? c.name : "Printer"; }

static void portalCode(UiMessage& m, const char* what) {
  char url[48];
  snprintf(url, sizeof(url), "http://%s/", WiFi.localIP().toString().c_str());
  strlcpy(m.qr, url, sizeof(m.qr));
  strlcpy(m.qrHint, what, sizeof(m.qrHint));
}

static void connectingPrinter(UiMessage& m, const PrinterConfig& c, uint32_t seconds) {
  char b[72];
  strlcpy(m.title, "Connecting to printer", sizeof(m.title));
  strlcpy(m.big, nameOf(c), sizeof(m.big));
  m.art = UI_ART_SPINNER;
  m.accent = rgb888(CLR_ORANGE);
  const bool cloud = isCloudMode(c.mode);
  snprintf(b, sizeof(b), "%s \xC2\xB7 %s \xC2\xB7 %lu s", cloud ? "Cloud" : "LAN",
           cloud ? (c.serial[0] ? c.serial : "no serial number") : (c.ip[0] ? c.ip : "no IP address"), (unsigned long)seconds);
  lineOf(m, b, m.dim);
  const MqttDiag& d = getMqttDiag(rotState.displayIndex);
  if (!(d.attempts + d.probes)) return;
  snprintf(b, sizeof(b), "Attempt %lu", (unsigned long)(d.attempts + d.probes));
  lineOf(m, b, m.dim);
  if (!d.lastRc) return;
  if (cloud && (d.lastRc == 4 || d.lastRc == 5)) {
    lineOf(m, "Bambu Cloud sign-in expired. Sign in again in the portal.", rgb888(CLR_RED));
    portalCode(m, "Open the portal");
  } else {
    snprintf(b, sizeof(b), "Error: %s", mqttRcToString(d.lastRc));
    lineOf(m, b, rgb888(CLR_RED));
  }
}

static void powerConfirm(UiMessage& m) {
  PowerConfirmView v;
  if (!powerConfirmGetView(&v)) return;
  if (v.warn) {                      // a print is running: make it hard to miss
    m.bg = 0xB00000;
    m.track = 0x5C0000;
    m.titleColor = m.bigColor = m.dim = 0xFFFFFF;
  }
  const char* name = v.name && v.name[0] ? v.name : "printer";
  if (v.phase == 2) {
    strlcpy(m.big, "Sending...", sizeof(m.big));
    m.sending = true;
    return;
  }
  if (v.phase == 3) {
    strlcpy(m.title, name, sizeof(m.title));
    strlcpy(m.big, v.resultOk ? (v.desiredOn ? "Turned on" : "Turned off") : "The plug does not answer", sizeof(m.big));
    if (!v.warn) m.bigColor = rgb888(v.resultOk ? CLR_GREEN : CLR_ORANGE);
    return;
  }
  strlcpy(m.title, v.desiredOn ? "Turn on the printer?" : "Turn off the printer?", sizeof(m.title));
  strlcpy(m.big, name, sizeof(m.big));
  m.art = UI_ART_RING;
  m.value = v.progress;
  m.accent = rgb888(CLR_GREEN);
  if (v.warn) lineOf(m, "It is printing right now", 0xFFFFFF);
  lineOf(m, "Hold anywhere to confirm, tap to cancel", m.dim);
  if (v.offline) lineOf(m, "The plug does not answer", v.warn ? 0xFFFFFF : rgb888(CLR_ORANGE));
}

bool uiIsMessage() {
  if (otaUploadProgress() >= 0 || isOtaAutoInProgress()) return true;
  switch (getScreenState()) {
    case SCREEN_SPLASH:
    case SCREEN_AP_MODE:
    case SCREEN_CONNECTING_WIFI:
    case SCREEN_WIFI_CONNECTED:
    case SCREEN_CONNECTING_MQTT:
    case SCREEN_OTA_UPDATE:
    case SCREEN_PORTAL_PIN:
    case SCREEN_POWER_CONFIRM: return true;
    case SCREEN_IDLE:          return displayedPrinterOff() || !isPrinterConfigured(rotState.displayIndex);
    case SCREEN_PRINTING:      return displayedPrinterOff();
    default:                   return false;
  }
}

bool uiMessageFill(UiMessage& m) {
  memset(&m, 0, sizeof(m));
  const DisplaySettings& d = dispSettings;
  m.bg = rgb888(d.bgColor);
  m.track = over(0x93C8F3, m.bg, 22);
  m.text = m.titleColor = m.bigColor = rgb888(d.textColor);
  m.dim = rgb888(d.textDimColor);
  m.accent = rgb888(CLR_BLUE);

  const int upload = otaUploadProgress();
  if (upload >= 0) {
    strlcpy(m.title, "Updating the firmware", sizeof(m.title));
    m.art = UI_ART_BAR;
    m.value = upload / 100.0f;
    m.accent = rgb888(d.progressBarColor);
    lineOf(m, upload < 100 ? "Do not turn the power off" : "Restarting...", upload < 100 ? rgb888(CLR_ORANGE) : m.text);
    return true;
  }

  // Not a case of the switch below: in setup mode the screen state stays SCREEN_AP_MODE.
  const char* job = getOtaAutoStatus();
  if (isOtaAutoInProgress() || !strcmp(job, "done")) {
    const bool done = !strcmp(job, "done");
    strlcpy(m.title, isWifiChipUpdate() ? "Updating the WiFi chip" : "Updating the firmware", sizeof(m.title));
    m.art = UI_ART_BAR;
    m.value = getOtaAutoProgress() / 100.0f;
    m.accent = rgb888(d.progressBarColor);
    if (!done && !isWifiChipUpdate()) lineOf(m, job, m.dim);
    lineOf(m, done ? "Restarting..." : "Do not turn the power off", done ? m.text : rgb888(CLR_ORANGE));
    return true;
  }

  static ScreenState last = SCREEN_SPLASH;
  static uint8_t lastSlot = 0xFF;
  static uint32_t since = 0;
  const ScreenState now = getScreenState();
  if (now != last || rotState.displayIndex != lastSlot) {
    last = now;
    lastSlot = rotState.displayIndex;
    since = millis();
  }
  const uint8_t slot = rotState.displayIndex < MAX_PRINTERS ? rotState.displayIndex : 0;
  const PrinterConfig& c = printers[slot].config;

  if ((now == SCREEN_IDLE || now == SCREEN_PRINTING || now == SCREEN_CONNECTING_MQTT) && displayedPrinterOff()) {
    strlcpy(m.title, nameOf(c), sizeof(m.title));
    if (!tasmotaPrinterOffForSlot(slot)) {
      strlcpy(m.big, "Printer is starting", sizeof(m.big));
      m.art = UI_ART_SPINNER;
      return true;
    }
    strlcpy(m.big, "Printer off", sizeof(m.big));
    m.bigColor = rgb888(CLR_ORANGE);
    if (d.buttonPowerControl && tasmotaControlPlugForSlot(slot) != 0xFF) lineOf(m, "Hold to turn it on", m.dim);
    return true;
  }

  switch (now) {
    case SCREEN_SPLASH:
      strlcpy(m.big, "BambuHelper", sizeof(m.big));
      m.bigColor = rgb888(CLR_GREEN);
      lineOf(m, "Printer Monitor", m.dim);
      lineOf(m, FW_VERSION, m.dim);
      return true;
    case SCREEN_AP_MODE: {
      char why[32], b[72];
#if WIFI_VIA_COPROCESSOR
      if (coprocOfferPending()) {
        char have[24], want[24];
        coprocVersions(have, want, sizeof(have));
        const bool failed = isWifiChipUpdate() && !strncmp(job, "failed", 6);
        strlcpy(m.title, failed ? "The update did not work" : "The WiFi chip needs an update", sizeof(m.title));
        m.titleColor = rgb888(CLR_ORANGE);
        if (failed) lineOf(m, job, m.text);
        else {
          snprintf(b, sizeof(b), "Its firmware (%s) is too old to join your WiFi network.", strcmp(have, "0.0.0") ? have : "unknown");
          lineOf(m, b, m.text);
        }
        snprintf(b, sizeof(b), "Version %s is built in. It takes about 15 seconds.", want);
        lineOf(m, b, m.text);
        lineOf(m, "Keep the power connected until the restart.", m.dim);
#if COPROC_DRY_RUN
        lineOf(m, "TEST RUN: nothing is written to the chip.", rgb888(CLR_GREEN));
#endif
        strlcpy(m.button[0], failed ? "Try again" : "Update", sizeof(m.button[0]));
        strlcpy(m.button[1], "Later", sizeof(m.button[1]));
        return true;
      }
#endif
      wifiFailText(why, sizeof(why));
      strlcpy(m.title, why[0] ? why : "WiFi setup", sizeof(m.title));
      m.titleColor = rgb888(why[0] ? CLR_RED : CLR_GREEN);
      snprintf(m.big, sizeof(m.big), "%s%04X", WIFI_AP_PREFIX, (unsigned)(ESP.getEfuseMac() & 0xFFFF));
      lineOf(m, "Join this network with your phone or computer.", m.text);
      snprintf(b, sizeof(b), "Password: %s", WIFI_AP_PASSWORD);
      lineOf(m, b, m.text);
      lineOf(m, "Then open 192.168.4.1 in a browser.", m.dim);
      snprintf(m.qr, sizeof(m.qr), "WIFI:T:WPA;S:%s;P:%s;;", m.big, WIFI_AP_PASSWORD);
      strlcpy(m.qrHint, "Scan to join the network", sizeof(m.qrHint));
      return true;
    }
    case SCREEN_CONNECTING_WIFI:
      strlcpy(m.title, "Connecting to WiFi", sizeof(m.title));
      strlcpy(m.big, wifiSSID, sizeof(m.big));
      utf8TrimPartial(m.big);
      m.art = UI_ART_SPINNER;
      return true;
    case SCREEN_WIFI_CONNECTED:
    case SCREEN_IDLE:
      if (now == SCREEN_IDLE && isPrinterConfigured(slot)) return false;
      strlcpy(m.title, "WiFi connected", sizeof(m.title));
      m.titleColor = rgb888(CLR_GREEN);
      strlcpy(m.big, WiFi.localIP().toString().c_str(), sizeof(m.big));
      if (isAnyPrinterConfigured()) return true;
      lineOf(m, "No printer set up yet.", m.text);
      lineOf(m, "Open this address in a browser to add one.", m.dim);
      portalCode(m, "Scan to open the portal");
      return true;
    case SCREEN_CONNECTING_MQTT:
      connectingPrinter(m, c, (millis() - since) / 1000);
      return true;
    case SCREEN_OTA_UPDATE:                     // failed, and loop() has not moved on yet
      strlcpy(m.title, isWifiChipUpdate() ? "Updating the WiFi chip" : "Updating the firmware", sizeof(m.title));
      lineOf(m, job, m.text);
      return true;
    case SCREEN_PORTAL_PIN: {
      const char* pin = portalAuthScreenPin();
      if (!pin) return false;                   // main.cpp closes the screen next loop
      strlcpy(m.title, "Portal PIN", sizeof(m.title));
      strlcpy(m.big, pin, sizeof(m.big));
      m.digits = true;
      m.bigColor = rgb888(d.statusOkColor);
      lineOf(m, "Type it in the browser. Valid for 2 minutes.", m.text);
      lineOf(m, "Tap to hide", m.dim);
      return true;
    }
    case SCREEN_POWER_CONFIRM:
      powerConfirm(m);
      return true;
    default:
      return false;
  }
}

#endif  // HAS_UI_LVGL
