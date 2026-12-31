#ifndef UI_MODEL_H
#define UI_MODEL_H

// Everything the large-screen print view shows, as plain data. Filled in loop()
// (ui_model.cpp), read by the LVGL task. No Arduino or LVGL types on purpose:
// tools/ui_sim renders the same screens on a PC from hand-made models.
// Colours are 0xRRGGBB.

#include <stdint.h>

static const int UI_GAUGES = 6;
static const int UI_AMS_UNITS = 6;
static const int UI_TRAYS = 9;                  // AMS 3H; the others have 4 or 1
static const int UI_HISTORY = 180;              // one sample per 10 s = 30 min
static const int16_t UI_NO_SAMPLE = INT16_MIN;

struct UiGauge {
  bool     used;
  bool     plate;           // a picture tile; the values are its stand-in
  float    frac;            // 0..1
  uint32_t arc, labelColor, valueColor;
  char     value[12], sub[12], label[24];
};

struct UiTray {
  bool     present;
  uint32_t color;
  int8_t   remain;          // percent, -1 = unknown
  char     type[16], left[8];
  bool     drying;          // this very slot, where the unit says so
};

struct UiAms {
  char     title[24];
  char     humidity[8], temp[8];   // "" = not reported
  uint32_t humidityColor;
  bool     drying;
  char     dryLeft[24];     // time, and the heated zone's temperature if it has one
  uint16_t dryRemain, dryTotal;    // minutes, total 0 = unknown
  float    dryTemp;
  uint8_t  trays;
  int8_t   active;          // feeding tray, -1 = none
  UiTray   tray[UI_TRAYS];
};

// One AMS unit that is drying.
struct UiDryUnit {
  char     title[24], left[16], total[16], at[32];   // "" = not known
  char     temp[8], humidity[8];
  uint32_t humidityColor;
  uint16_t minutes;
  float    progress;        // 0..1, -1 = unknown
};

enum UiMode : uint8_t { UI_PRINT, UI_READY, UI_DONE, UI_DRY };

struct UiModel {
  UiMode   mode;
  uint32_t bg, panel, track, text, dim, accent;

  char     printer[24];
  uint32_t printerColor;
  char     job[128];
  char     state[20];
  uint32_t stateColor;
  uint8_t  printerCount, printerIndex;

  float    progress;        // 0..1
  uint32_t progressColor;
  UiGauge  gauge[UI_GAUGES];   // ready / done: only the lower row, 3..5
  char     clock[8], ampm[4], date[40];        // ready; drying: in the header
  char     headline[32], details[64];          // done
  uint32_t headlineColor;
  char     info[48];        // finish time, stage or alert
  uint32_t infoColor;

  uint8_t  dryCount;        // drying: one card per unit, in place of the gauges
  UiDryUnit dry[UI_AMS_UNITS];
  float    dryProgress;     // of the unit that ends first
  char     resting[24];     // drying: what the printer itself is up to

  uint8_t  amsCount;
  UiAms    ams[UI_AMS_UNITS];

  char     filament[16];    // "" = nothing feeds
  uint32_t filamentColor;
  uint16_t layer, layers;
  char     power[16];       // "" = no smart plug
  char     door[24];        // "" = no sensor
  uint32_t doorColor;
  char     speed[12];
  uint32_t speedColor;
  int8_t   rssi;            // the printer's own WiFi, 0 = unknown

  uint32_t plateGen;        // 0 = no picture, changes with the pixels
  bool     chartFirst;      // chart rather than the preview until a tap
  int16_t  plateSize;       // side in px; native RGB565, passed separately

  char     alert[160];      // worst active error, "" = none; takes the bottom bar
  char     alertCode[24];
  uint32_t alertColor;

  bool     shimmer;         // a light runs along the progress bar
  bool     gaugeShine;      // ... and along the gauges
  uint8_t  easing;          // arc easing: 0 off, 1 slow, 2 normal, 3 fast
  int16_t  tempMax;         // chart scale
  uint32_t historyGen;
  bool     chamber;                   // the printer has a chamber sensor
  int16_t  history[3][UI_HISTORY];   // nozzle, bed, chamber; oldest first
  uint32_t historyColor[3];
};

static const int UI_ERRORS = 9;

struct UiError {
  uint32_t    color;
  char        label[32], code[24];
  const char* text;         // static storage
};

struct UiErrors {
  uint32_t bg, panel, text, dim, button;
  char     printer[24];
  char     url[48];         // portal address for the QR code, "" = none
  uint8_t  count, more;
  UiError  item[UI_ERRORS];
};

static const int UI_CLOCK_PRINTERS = 4;

struct UiClockPrinter {
  char     name[24], state[24], left[12];
  uint32_t stateColor;
  bool     printing;        // progress and time left are valid
  float    progress;
};

struct UiClock {
  uint32_t bg, panel, track, text, dim, timeColor, dateColor;
  char     time[8], ampm[4], date[40];
  uint8_t  count;           // 0 = no printer cards
  UiClockPrinter printer[UI_CLOCK_PRINTERS];
};

enum UiArt : uint8_t { UI_ART_NONE, UI_ART_SPINNER, UI_ART_BAR, UI_ART_RING };
static const int UI_MESSAGE_LINES = 4, UI_MESSAGE_BUTTONS = 2;

struct UiMessage {
  uint32_t bg, track, text, dim, accent;
  char     title[48], big[48];
  uint32_t titleColor, bigColor;
  bool     digits;          // `big` is digits only: draw it huge
  char     line[UI_MESSAGE_LINES][72];
  uint32_t lineColor[UI_MESSAGE_LINES];
  UiArt    art;
  float    value;           // 0..1 for bar and ring
  bool     sending;         // the plug command waits until this frame is on the glass
  char     qr[160], qrHint[48];
  char     button[UI_MESSAGE_BUTTONS][16];   // first = the main one
};

#endif  // UI_MODEL_H
