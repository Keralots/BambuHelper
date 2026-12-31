// Renders the LVGL screens on a PC, one PPM per made-up printer state.
// Build and run with tools/ui_sim/run.sh.
#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>
#include "panel_fb.h"
#include "ui_lvgl/screen_breakout.h"
#include "ui_lvgl/screen_clock.h"
#include "ui_lvgl/screen_errors.h"
#include "ui_lvgl/glow_band.h"
#include "ui_lvgl/screen_gauges.h"
#include "ui_lvgl/screen_message.h"

static const int W = PANEL_W, H = PANEL_H;
static uint16_t fb[2][W * H];
static uint16_t* shown = fb[0];
static uint32_t now = 1;
static uint16_t plate[400 * 400];

static void flush(lv_display_t* d, const lv_area_t*, uint8_t* px) {
  if (lv_display_flush_is_last(d)) shown = (uint16_t*)px;
  lv_display_flush_ready(d);
}
static void run(int ms) { for (int i = 0; i < ms; i += 5) { now += 5; lv_timer_handler(); } }

static void save(const char* dir, const char* name) {
  FILE* f = fopen((std::string(dir) + "/" + name + ".ppm").c_str(), "wb");
  if (!f) return;
  fprintf(f, "P6\n%d %d\n255\n", W, H);
  for (int i = 0; i < W * H; i++) {
    const uint16_t v = shown[i];
    const uint8_t p[3] = {(uint8_t)((v >> 11) * 255 / 31), (uint8_t)((v >> 5 & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31)};
    fwrite(p, 1, 3, f);
  }
  fclose(f);
}

static void gauge(UiModel& m, int i, float frac, uint32_t c, const char* v, const char* sub, const char* label) {
  UiGauge& g = m.gauge[i];
  g.used = true;
  g.frac = frac;
  g.arc = g.labelColor = c;
  g.valueColor = 0xFFFFFF;
  snprintf(g.value, sizeof(g.value), "%s", v);
  snprintf(g.sub, sizeof(g.sub), "%s", sub);
  snprintf(g.label, sizeof(g.label), "%s", label);
}

struct T { const char* type; uint32_t color; int remain; };
static void ams(UiModel& m, const char* title, int hum, int temp, std::vector<T> t, int active = -1) {
  UiAms& a = m.ams[m.amsCount++];
  snprintf(a.title, sizeof(a.title), "%s", title);
  snprintf(a.humidity, sizeof(a.humidity), "%d%%", hum);
  snprintf(a.temp, sizeof(a.temp), "%d\xC2\xB0", temp);
  a.humidityColor = hum <= 35 ? 0x00FF00 : hum <= 50 ? 0xFFFF00 : 0xFF7D00;
  a.trays = (uint8_t)t.size();
  a.active = (int8_t)active;
  for (size_t i = 0; i < t.size(); i++) {
    a.tray[i].present = t[i].type != nullptr;
    if (!t[i].type) continue;
    a.tray[i].color = t[i].color;
    a.tray[i].remain = (int8_t)t[i].remain;
    snprintf(a.tray[i].type, sizeof(a.tray[i].type), "%s", t[i].type);
    if (t[i].remain < 0) strcpy(a.tray[i].left, "?");
    else snprintf(a.tray[i].left, sizeof(a.tray[i].left), "%u%%", (unsigned)t[i].remain % 101);
  }
}

static UiModel base(const char* name, const char* job, float p) {
  UiModel m;
  memset(&m, 0, sizeof(m));
  m.panel = 0x10161B; m.track = 0x1B2731; m.text = 0xFFFFFF; m.dim = 0xC6C3C6; m.accent = 0x00FF00;
  snprintf(m.printer, sizeof(m.printer), "%s", name);
  m.printerColor = m.stateColor = m.progressColor = m.infoColor = 0x00FF00;
  snprintf(m.job, sizeof(m.job), "%s", job);
  strcpy(m.state, "RUNNING");
  m.printerCount = 1;
  m.progress = p;
  strcpy(m.speed, "Standard"); m.speedColor = 0x00FF00;
  m.rssi = -58;
  m.easing = 2;
  m.shimmer = m.gaugeShine = true;
  m.tempMax = 300;
  m.historyGen = 1;
  m.chamber = true;
  m.historyColor[0] = 0xFF7D00; m.historyColor[1] = 0x00FFFF; m.historyColor[2] = 0x00FF00;
  for (int k = 0; k < UI_HISTORY; k++) {
    const bool none = k < 40;
    const float t = (k - 40) / 25.0f;
    m.history[0][k] = none ? UI_NO_SAMPLE : (int16_t)(t < 1 ? 25 + 197 * t : 220 + 2 * sinf(k));
    m.history[1][k] = none ? UI_NO_SAMPLE : (int16_t)(t < 1.4f ? 23 + 23 * t : 55);
    m.history[2][k] = none ? UI_NO_SAMPLE : (int16_t)(22 + k / 20);
  }
  return m;
}

// A plain picture with an edge, enough to judge size and the progress cut.
static void makePlate(UiModel& m, uint32_t color) {
  const int s = gaugesPlateSize(m);
  m.plateSize = (int16_t)s;
  static uint32_t gen = 0;
  m.plateGen = s ? ++gen : 0;
  auto to565 = [](uint32_t c) { return (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x7E0) | (c >> 3 & 0x1F)); };
  for (int y = 0; y < s; y++)
    for (int x = 0; x < s; x++) {
      const float dx = (x - s / 2.0f) / (s / 2.0f), dy = (y - s / 2.0f) / (s / 2.0f);
      const float r = 0.45f + 0.3f * sinf(3.4f * dy + 0.6f);
      const bool in = fabsf(dy) < 0.92f && fabsf(dx) < r;
      const int shade = 100 - (int)(55 * (dx / r + 1) / 2);
      const uint32_t c = ((color >> 16 & 0xFF) * shade / 100) << 16 | ((color >> 8 & 0xFF) * shade / 100) << 8 | (color & 0xFF) * shade / 100;
      plate[y * s + x] = to565(in ? c : m.panel);
    }
}

int main(int argc, char** argv) {
  const char* out = argc > 1 ? argv[1] : ".";
  lv_init();
  lv_tick_set_cb([]() { return now; });
  lv_display_t* d = lv_display_create(W, H);
  lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
  lv_display_set_buffers(d, fb[0], fb[1], sizeof(fb[0]), LV_DISPLAY_RENDER_MODE_DIRECT);
  lv_display_set_flush_cb(d, flush);
  lv_obj_t* const gaugesScreen = gaugesCreate(nullptr);
  lv_screen_load(gaugesScreen);

  const std::vector<T> A = {{"PETG", 0xE0E0E0, -1}, {nullptr, 0, 0}, {"PLA", 0xE8C070, 97}, {"PLA Wood", 0x5A3428, 67}};
  const std::vector<T> B = {{"PLA", 0xB46A42, 80}, {"PLA", 0xFFFFFF, 88}, {"PLA Basic", 0x00AE42, 71}, {"PLA", 0xFF8A30, 92}};
  const std::vector<T> C = {{"PLA", 0x9A9AA6, 60}, {"PLA", 0xB0482E, 45}, {"PLA", 0x8A6640, 90}, {"PLA Silk", 0xFFC800, 99}};
  const std::vector<T> P = {{"PLA Matte", 0x1C1C1E, 64}, {"PLA", 0xFFFFFF, 88}, {"PETG", 0x2A62C8, 31}, {"PLA", 0xD8342C, 8}};

  UiModel h = base("H2C", "Vertical case for Guition, plate 2", 0.63f);
  gauge(h, 0, .63f, 0x00FF00, "63%", "1h 15m", "Progress");
  gauge(h, 1, .73f, 0xFF7D00, "220", "/220", "Nozzle L");
  gauge(h, 2, .14f, 0xFF7D00, "41", "", "Nozzle R");
  gauge(h, 3, .46f, 0x00FFFF, "55", "/55", "Bed");
  gauge(h, 4, .70f, 0x00FFFF, "70", "", "Part");
  gauge(h, 5, .55f, 0x00FF00, "33", "", "Chamber");
  strcpy(h.info, "21:16 \xC2\xB7 1h 15m");
  ams(h, "AMS A", 26, 30, A); ams(h, "AMS B", 30, 32, B, 2); ams(h, "AMS C", 33, 27, C);
  ams(h, "AMS HT 1", 46, 25, {{"PETG", 0x8E9290, 100}}); ams(h, "AMS HT 2", 35, 30, {{"PLA", 0x1C1C1E, -1}});
  strcpy(h.filament, "PLA Basic"); h.filamentColor = 0x00AE42; h.layer = 105; h.layers = 319;
  strcpy(h.power, "208 W"); strcpy(h.door, "Door closed"); h.doorColor = 0x00FF00;
  gaugesUpdate(h, nullptr); run(400); save(out, "1_h2c");
  UiModel ht = h;                 // no room for the panel: the picture takes a gauge's place
  ht.gauge[3].plate = true;
  makePlate(ht, 0xD8A040);
  gaugesUpdate(ht, plate); run(400); save(out, "1b_h2c_plate_tile");

  UiModel p = base("P1S", "Cable clips x12", 0.72f);
  gauge(p, 0, .72f, 0x00FF00, "72%", "46m", "Progress");
  gauge(p, 1, .73f, 0xFF7D00, "220", "/220", "Nozzle");
  gauge(p, 2, .46f, 0x00FFFF, "55", "/55", "Bed");
  gauge(p, 3, 1, 0x00FFFF, "100", "", "Part");
  gauge(p, 4, .4f, 0xFF7D00, "40", "", "Aux");
  gauge(p, 5, .3f, 0x00FF00, "30", "", "Chamber");
  strcpy(p.info, "18:52 \xC2\xB7 46m");
  ams(p, "AMS A", 24, 29, P, 0);
  strcpy(p.filament, "PLA Matte"); p.filamentColor = 0x1C1C1E; p.layer = 182; p.layers = 216; strcpy(p.power, "142 W");
  UiModel chart = p;
  gaugesUpdate(chart, nullptr); run(1500); save(out, "2_p1s_chart");
  makePlate(p, 0xD8A040);
  gaugesUpdate(p, plate); run(400); save(out, "3_p1s_plate");

  UiModel t = p;
  t.amsCount = 0; memset(t.ams, 0, sizeof(t.ams));
  ams(t, "AMS A", 24, 29, P, 0);
  ams(t, "AMS HT 1", 58, 65, {{"PA6-CF", 0x303030, 55}});
  t.ams[1].drying = true; strcpy(t.ams[1].dryLeft, "3h 20m");
  t.printerCount = 2; t.printerIndex = 1;
  makePlate(t, 0x4060D0);
  gaugesUpdate(t, plate); run(1500); save(out, "4_two_units");

  UiModel n = p;
  n.amsCount = 0; memset(n.ams, 0, sizeof(n.ams));
  strcpy(n.printer, "A1 mini"); strcpy(n.filament, "PETG"); n.filamentColor = 0x2A62C8; n.power[0] = 0;
  makePlate(n, 0x2A62C8);
  gaugesUpdate(n, plate); run(1500); save(out, "5_no_ams");

  UiModel w = h;
  strcpy(w.printer, "Drukarka w gara\xC5\xBCu"); 
  strcpy(w.job, "necron_obelisk_lamp_3mf_Colour Filter and a very long name that never ends, p\xC5\x82yta 12 z 14");
  strcpy(w.state, "PAUSE"); w.stateColor = w.infoColor = 0xFFFF00; strcpy(w.info, "PAUSED"); w.printerCount = 4;
  gauge(w, 0, 1, 0x00FF00, "100%", "123h 59m", "Post\xC4\x99p druku");
  gauge(w, 5, 1, 0xFFFF00, "1.2kW", "", "Power");
  w.gauge[4].used = false;
  strcpy(w.speed, "Ludicrous"); w.speedColor = 0xFF0000; strcpy(w.power, "1180 W"); w.layer = 1105; w.layers = 12319;
  strcpy(w.door, "Door open"); w.doorColor = 0xFF7D00;
  gaugesUpdate(w, nullptr); run(1500); save(out, "6_worst_case");

  UiModel r = p;
  r.mode = UI_READY; r.progress = 0; r.job[0] = 0; r.plateGen = 0;
  for (int i = 0; i < 6; i++) r.gauge[i].used = false;
  gauge(r, 3, .07f, 0xFF7D00, "22", "", "Nozzle"); gauge(r, 4, .2f, 0x00FFFF, "25", "", "Bed"); gauge(r, 5, .5f, 0x00FF00, "30", "", "Chamber");
  strcpy(r.state, "IDLE"); strcpy(r.info, "Ready"); strcpy(r.clock, "14:52"); strcpy(r.date, "Thursday, 24 December"); r.power[0] = 0;
  gaugesUpdate(r, nullptr); run(1500); save(out, "7_ready");
  strcpy(r.clock, "12:08"); strcpy(r.ampm, "PM"); r.amsCount = 0; memset(r.ams, 0, sizeof(r.ams)); r.filament[0] = 0;
  gaugesUpdate(r, nullptr); run(1500); save(out, "8_ready_no_ams");

  UiModel f = p;
  f.mode = UI_DONE; f.progress = 1; f.info[0] = 0;
  for (int i = 0; i < 6; i++) f.gauge[i].used = false;
  gauge(f, 3, .4f, 0xFF7D00, "121", "", "Nozzle"); gauge(f, 4, .4f, 0x00FFFF, "48", "", "Bed"); gauge(f, 5, .5f, 0x00FF00, "30", "", "Chamber");
  strcpy(f.state, "FINISH"); strcpy(f.headline, "Print complete!"); f.headlineColor = 0x00FF00; f.layer = f.layers;
  strcpy(f.details, "Finished at 18:52 \xC2\xB7 216 layers \xC2\xB7 0.42 kWh");
  makePlate(f, 0xD8A040);
  gaugesUpdate(f, plate); run(1500); save(out, "9_done");

  const std::vector<T> N = {{"PLA Basic", 0xFFFFFF, 77}, {"PLA Basic", 0x6F5034, 14}, {"PLA Basic", 0x0086D6, 85}, {"PETG Basic", 0xFFFFFF, 49},
                            {"PLA Basic", 0xEC008C, 98}, {"PLA", 0xBB3D43, 82}, {"PLA Basic", 0xF4EE2A, 99}, {"PLA", 0x161616, 71}, {"PLA", 0xFFFFFF, -1}};
  UiModel h3 = p;
  strcpy(h3.printer, "H3C"); h3.amsCount = 0; memset(h3.ams, 0, sizeof(h3.ams));
  ams(h3, "AMS 3H", 25, 34, N, 0);
  h3.ams[0].drying = true; strcpy(h3.ams[0].dryLeft, "4h 43m \xC2\xB7 55\xC2\xB0"); h3.ams[0].tray[5].drying = h3.ams[0].tray[7].drying = true;
  makePlate(h3, 0xD8A040);
  gaugesUpdate(h3, plate); run(1500); save(out, "a_h3c");
  UiModel p3 = p;
  strcpy(p3.printer, "P3C"); p3.amsCount = 0; memset(p3.ams, 0, sizeof(p3.ams));
  ams(p3, "AMS", 25, 34, std::vector<T>(N.begin(), N.begin() + 7), 3);
  ams(p3, "AMS HT", 25, 34, {{"PETG", 0x8E9290, 100}});
  gaugesUpdate(p3, nullptr); run(1500); save(out, "b_p3c_plus_ht");

  UiModel al = h;
  strcpy(al.alert, "AMS A Slot 4 filament has run out. Please insert a new filament and resume the print from the printer's screen.");
  strcpy(al.alertCode, "0700-2300-0001-0004"); al.alertColor = 0xFF7D00;
  strcpy(al.state, "ERR"); al.stateColor = 0xFF7D00;
  al.ams[3].drying = true; strcpy(al.ams[3].dryLeft, "11h 20m");
  gaugesUpdate(al, nullptr); run(1500); save(out, "c_alert");

  static UiErrors e;
  e.panel = 0x10161B; e.button = 0x293844; e.text = 0xFFFFFF; e.dim = 0xC6C3C6;
  strcpy(e.printer, "H2C"); strcpy(e.url, "http://192.168.1.14/");
  auto err = [&](uint32_t c, const char* l, const char* code, const char* t) {
    UiError& x = e.item[e.count++]; x.color = c; strcpy(x.label, l); strcpy(x.code, code); x.text = t; };
  err(0xFF7D00, "AMS SERIOUS", "0700-2300-0001-0004", "AMS A Slot 4 filament has run out. Please insert a new filament.");
  lv_screen_load(errorsCreate(nullptr));
  errorsUpdate(e); run(300); save(out, "d_error_one");
  err(0xFF0000, "PRINT ERROR", "0300-8003", "Spaghetti defects were detected by the AI Print Monitoring. Please check the quality of the printed model before continuing your print.");
  err(0xFFFF00, "MC COMMON", "0300-9300-0003-0001", "Chamber door is open.");
  err(0xFF7D00, "MAINBOARD SERIOUS", "0500-0500-0001-0007", "MQTT command verification failed. Please update Studio, including the network plugin, or Handy to the latest version, then restart the software and try again.");
  err(0xFFFF00, "XCAM COMMON", "0C00-0300-0002-0010", "Your printer seems to be printing without extruding.");
  e.more = 2;
  errorsUpdate(e); run(300); save(out, "e_error_list");

  static UiClock c;
  c.panel = 0x10161B; c.track = 0x1B2731; c.text = c.timeColor = 0xFFFFFF; c.dim = c.dateColor = 0xC6C3C6;
  strcpy(c.time, "14:52"); strcpy(c.date, "Thu 24.12.2026");
  auto pr = [&](const char* n, const char* s, uint32_t col, float p, const char* left) {
    UiClockPrinter& x = c.printer[c.count++]; strcpy(x.name, n); strcpy(x.state, s); x.stateColor = col; x.printing = p >= 0; x.progress = p < 0 ? 0 : p; strcpy(x.left, left); };
  lv_screen_load(clockCreate());
  clockUpdate(c); run(300); save(out, "f_clock_plain");
  pr("H2C", "Printing \xC2\xB7 63%", 0x00FF00, .63f, "1h 15m");
  clockUpdate(c); run(300); save(out, "g_clock_one");
  pr("P1S", "Ready", 0x00FF00, -1, ""); pr("Drukarka w gara\xC5\xBCu", "Drying \xC2\xB7 3h 20m", 0xFFB020, -1, ""); pr("A1 mini", "Paused \xC2\xB7 8%", 0xFFFF00, .08f, "12h 40m");
  strcpy(c.time, "12:08"); strcpy(c.ampm, "PM");
  clockUpdate(c); run(300); save(out, "h_clock_four");

  auto msg = []() { UiMessage x; memset(&x, 0, sizeof(x)); x.track = 0x202C35; x.text = x.titleColor = x.bigColor = 0xFFFFFF; x.dim = 0xC6C3C6; x.accent = 0x319AFF; return x; };
  auto line = [](UiMessage& x, const char* t, uint32_t c) { for (int i = 0; i < UI_MESSAGE_LINES; i++) if (!x.line[i][0]) { strcpy(x.line[i], t); x.lineColor[i] = c; return; } };
  lv_screen_load(messageCreate([](int) {}));
  UiMessage x = msg();
  strcpy(x.title, "WiFi setup"); x.titleColor = 0x00FF00; strcpy(x.big, "BambuHelper-F6E8");
  line(x, "Join this network with your phone or computer.", x.text); line(x, "Password: bambu1234", x.text); line(x, "Then open 192.168.4.1 in a browser.", x.dim);
  strcpy(x.qr, "WIFI:T:WPA;S:BambuHelper-F6E8;P:bambu1234;;"); strcpy(x.qrHint, "Scan to join the network");
  messageUpdate(x); run(300); save(out, "i_wifi_setup");
  x = msg(); strcpy(x.title, "Connecting to printer"); strcpy(x.big, "H2C"); x.art = UI_ART_SPINNER; x.accent = 0xFF7D00;
  line(x, "Cloud \xC2\xB7 31B0000000000 \xC2\xB7 12 s", x.dim); line(x, "Attempt 2", x.dim); line(x, "Error: Connection timeout", 0xFF0000);
  messageUpdate(x); run(900); save(out, "j_connecting");
  x = msg(); strcpy(x.title, "Updating the firmware"); x.art = UI_ART_BAR; x.value = .42f; x.accent = 0x00FF00; line(x, "downloading", x.dim); line(x, "Do not turn the power off", 0xFF7D00);
  messageUpdate(x); run(300); save(out, "k_update");
  x = msg(); strcpy(x.title, "Portal PIN"); strcpy(x.big, "482913"); x.digits = true; x.bigColor = 0x00FF00; line(x, "Type it in the browser. Valid for 2 minutes.", x.text); line(x, "Tap to hide", x.dim);
  messageUpdate(x); run(300); save(out, "l_pin");
  x = msg(); x.bg = 0xB00000; x.track = 0x5C0000; x.dim = 0xFFFFFF; strcpy(x.title, "Turn off the printer?"); strcpy(x.big, "H2C"); x.art = UI_ART_RING; x.value = .6f; x.accent = 0x00FF00;
  line(x, "It is printing right now", 0xFFFFFF); line(x, "Hold anywhere to confirm, tap to cancel", 0xFFFFFF);
  messageUpdate(x); run(300); save(out, "m_power_confirm");
  x = msg(); strcpy(x.title, "H2C"); strcpy(x.big, "Printer off"); x.bigColor = 0xFF7D00; line(x, "Hold to turn it on", x.dim);
  messageUpdate(x); run(300); save(out, "n_printer_off");

  x = msg(); strcpy(x.big, "BambuHelper"); x.bigColor = 0x00FF00; line(x, "Printer Monitor", x.dim); line(x, "v3.9.5", x.dim);
  messageUpdate(x); run(300); save(out, "s_splash");

  UiModel dr = h;                 // the AMS column stays, the gauges give way to the units that dry
  dr.mode = UI_DRY; memset(dr.gauge, 0, sizeof(dr.gauge)); dr.speed[0] = 0;
  strcpy(dr.state, "DRYING"); strcpy(dr.clock, "20:41"); strcpy(dr.resting, "Printer idle"); dr.filament[0] = 0;
  dr.infoColor = dr.progressColor = dr.stateColor = 0xFFB020; dr.printerCount = 2;
  for (int i = 0; i < dr.amsCount; i++) dr.ams[i].active = -1;
  auto dry = [&](int unit, const char* t, const char* left, const char* total, const char* at, float p, int temp, int hum) {
    UiDryUnit& u = dr.dry[dr.dryCount++]; strcpy(u.title, t); strcpy(u.left, left); strcpy(u.total, total); strcpy(u.at, at); u.progress = p;
    snprintf(u.temp, sizeof(u.temp), "%d\xC2\xB0""C", temp); snprintf(u.humidity, sizeof(u.humidity), "%d%%", hum);
    u.humidityColor = hum <= 35 ? 0x00FF00 : 0xFFFF00;
    dr.ams[unit].drying = true; strcpy(dr.ams[unit].dryLeft, left);
    strcpy(dr.info, dr.dryCount == 1 ? at : ""); dr.dryProgress = LV_MAX(dr.dryProgress, p); };
  lv_screen_load(gaugesScreen);
  dry(3, "AMS HT 1", "3h 20m", "of 8h", "Ends 00:01 tomorrow", .58f, 65, 18);
  gaugesUpdate(dr, nullptr); run(1500); save(out, "t_dry_one");
  dry(1, "AMS B", "11h 5m", "of 12h", "Ends 07:46 tomorrow", .08f, 55, 41);
  gaugesUpdate(dr, nullptr); run(1500); save(out, "u_dry_two");
  dry(4, "AMS HT 2", "45m", "", "Ends 11:05 PM tomorrow", -1, 80, 25);
  gaugesUpdate(dr, nullptr); run(1500); save(out, "v_dry_three");
  dry(0, "AMS A", "1h 0m", "of 6h", "Ends 21:41", 1, 55, 30);
  gaugesUpdate(dr, nullptr); run(1500); save(out, "v2_dry_four");
  dry(2, "AMS C", "2h 10m", "of 4h", "Ends 22:51", .4f, 50, 33);
  gaugesUpdate(dr, nullptr); run(1500); save(out, "w_dry_five");
  gaugesUpdate(h, nullptr); run(1500); save(out, "w2_back_to_print");

  c.ampm[0] = 0; strcpy(c.time, "14:59");
  lv_screen_load(breakoutCreate());
  breakoutUpdate(c); run(20);
  auto play = [&](int ms) { for (int i = 0; i < ms; i += 5) { breakoutTick(); run(5); } };
  play(1500); save(out, "x_breakout_start");
  strcpy(c.time, "15:00"); breakoutUpdate(c); play(200); save(out, "y_breakout_hop");
  play(60000); save(out, "z_breakout_1min");
  // How long a wall lasts, and that it never gets stuck.
  for (int wall = 0; wall < 4; wall++) {
    int s = 0;
    const int before = breakoutWalls();
    while (breakoutWalls() == before && s < 1800) { play(1000); s++; }
    printf("breakout: wall %d cleared after %d s\n", wall, s);
  }

  std::vector<uint8_t> glow(glowBandBytes(W, H) + 64);
  glowBandCreate(W, H, (void*)(((uintptr_t)glow.data() + 63) & ~(uintptr_t)63));
  lv_screen_load(gaugesScreen);
  makePlate(f, 0xD8A040);      // the buffer held a smaller picture since
  gaugesUpdate(f, plate); run(1500);
  auto glowRun = [&](GlowLook l, int ms) { for (int i = 0; i < ms; i += 5) { glowBandSet(l); run(5); } };
  glowRun({true, 0, false, 0x00FF00, 255}, 1000); save(out, "o_glow_sweep");
  glowRun({true, 1, true, 0, 255}, 1000); save(out, "p_glow_pulse_rainbow");
  glowRun({true, 2, false, 0xFF0000, 255}, 1000); save(out, "q_glow_storm_red");
  glowRun({false, 0, false, 0, 0}, 100); save(out, "r_glow_gone");

  UiModel cf = h;
  strcpy(cf.ams[0].tray[0].type, "PLA-CF"); strcpy(cf.ams[0].tray[2].type, "PETG-CF"); strcpy(cf.ams[0].tray[3].type, "PA6-GF Black");
  gaugesUpdate(cf, nullptr); run(1500); save(out, "c2_long_types");
  UiModel nf = h3;
  strcpy(nf.ams[0].tray[1].type, "PETG-CF"); strcpy(nf.ams[0].tray[4].type, "PLA-CF"); nf.plateGen = 0;
  gaugesUpdate(nf, nullptr); run(1500); save(out, "c3_long_types_nine_slots");
  return 0;
}
