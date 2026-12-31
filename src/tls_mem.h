#pragma once
// Where TLS keeps its memory, see tls_mem.cpp.
#include "config.h"

#if TLS_RECORDS_IN_PSRAM
void tlsMemoryBegin();   // before the first connection
#else
inline void tlsMemoryBegin() {}
#endif
