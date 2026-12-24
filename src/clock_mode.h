#ifndef CLOCK_MODE_H
#define CLOCK_MODE_H

#include <stddef.h>
#include <time.h>

void drawClock();
void resetClock();
void clockDateText(const struct tm& now, char* out, size_t n);

#endif // CLOCK_MODE_H
