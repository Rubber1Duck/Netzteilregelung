#pragma once

#include <Adafruit_SH110X.h>

void beginStartAnimation(Adafruit_SH1106G &display);
bool updateStartAnimation(Adafruit_SH1106G &display, const char *version);
void cancelStartAnimation();
