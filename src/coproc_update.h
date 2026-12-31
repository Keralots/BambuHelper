#ifndef COPROC_UPDATE_H
#define COPROC_UPDATE_H

#include <Arduino.h>
#include "config.h"

#if WIFI_VIA_COPROCESSOR
// Firmware of the WiFi chip (ESP32-C6): what runs on it, and what this build expects.
void coprocVersions(char* installed, char* expected, size_t len);

// Setup mode with an outdated WiFi chip: the screen offers the update first, because
// an old chip can open its own network but not join one. "Later" lasts until the restart.
bool coprocOfferPending();
void coprocOfferDismiss();

// Write the firmware built into this image (coproc/) to the WiFi chip. Needs no
// network. Blocks the caller. True = written, and the chip was told to start it:
// whether it answered or not, WiFi needs a restart of this device now.
bool coprocInstall(void (*progress)(uint32_t done, uint32_t total), String& err);
#endif

#endif // COPROC_UPDATE_H
