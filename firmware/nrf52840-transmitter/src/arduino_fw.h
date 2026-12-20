// The Arduino core and TinyUSB headers. Our sources build with -Wall -Wextra (platformio.ini);
// the framework's own headers (Nordic SDK stubs) would add ~190 unused-parameter warnings that
// are not ours, so they are silenced for these includes only.
#pragma once
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include <Arduino.h>
#include <Adafruit_TinyUSB.h>   // USB serial (PlatformIO links it only when included)
#pragma GCC diagnostic pop
