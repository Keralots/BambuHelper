#ifndef COPROC_UPDATE_H
#define COPROC_UPDATE_H

#include <Arduino.h>
#include "config.h"

#if WIFI_VIA_COPROCESSOR
// Firmware of the WiFi chip (ESP32-C6): what runs on it, and what this build expects.
void coprocVersions(char* installed, char* expected, size_t len);

// Download the matching firmware from Espressif and write it to the WiFi chip.
// Blocks the caller. True = written, and the chip was told to start it: whether
// it answered or not, WiFi needs a restart of this device now.
bool coprocInstall(void (*progress)(uint32_t done, uint32_t total), String& err);
#endif

#endif // COPROC_UPDATE_H
