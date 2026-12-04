#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// 24 columns x 16 rows monochrome framebuffer, 0..15 brightness per pixel.
typedef uint8_t FrameBuffer[16][24];

esp_err_t panelInit();

// brightness 0..15, on=false blanks the panel (idle / proximity sleep).
void panelShow(const FrameBuffer fb, uint8_t brightness, bool on);
