#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <esp_system.h>
#include "config.h"

void initWebServer();
void handleWebServer();
const char* resetReasonText(esp_reset_reason_t r);

// Firmware upload from the portal: percent, 100 = done and about to restart,
// -1 = none.
int otaUploadProgress();

#if HAS_ONLINE_INSTALL
bool        isOtaAutoInProgress();
int         getOtaAutoProgress();
const char* getOtaAutoStatus();
#else
inline bool        isOtaAutoInProgress() { return false; }
inline int         getOtaAutoProgress()  { return 0; }
inline const char* getOtaAutoStatus()    { return ""; }
#endif

#endif // WEB_SERVER_H
