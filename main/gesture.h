#pragma once

#include <stdbool.h>
#include <stdint.h>

enum class Gesture : uint8_t {
    None = 0,
    Left,
    Right,
    Tap,
};

// Called for every decoded gesture and for proximity on/off transitions.
// presence=false only accompanies Gesture::None.
typedef void (*GestureCallback)(Gesture gesture, bool presence);

void gestureInit(GestureCallback cb);
const char* gestureName(Gesture g);
