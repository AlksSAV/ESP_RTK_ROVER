#pragma once

// I2C OLED status display (128x64, SH1106 or SSD1306) - see config.h.
// Replaces the LED indicators: shows the current fix, link, receiver init
// result, battery charge and NTRIP state.
//
// With USE_DISPLAY=0 both functions compile to nothing, so callers need no #if.

// Initialise the panel and show the boot screen. Call once from setup().
void displayBegin();

// Refresh the status screen. Call from loop(); redraws only when a value
// shown on screen has changed.
void displayTask();
