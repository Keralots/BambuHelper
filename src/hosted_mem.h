#ifndef HOSTED_MEM_H
#define HOSTED_MEM_H

#include "config.h"

#if WIFI_VIA_COPROCESSOR
// Keeps network buffers out of internal RAM. Call before WiFi starts.
void hostedMemoryBegin();
#endif

#endif // HOSTED_MEM_H
