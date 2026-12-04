#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(AIRNUT_MODEL_1S)
#define AIRNUT_IS_1S 1
#else
#define AIRNUT_IS_1S 0
#endif

struct BoardPins {
    int irL;
    int irR;
    int batAdc;
    int i2cSda;
    int i2cScl;

    int s8Tx;
    int s8Rx;

    int pmsTx;   // -1 when the machine has no laser PM module
    int pmsRx;

    // 1S: HT1632C 3-wire panel
    int htCs1;
    int htCs2;
    int htWr;
    int htData;

    // gen1: 74HC4514 row decoder + serial column driver
    int colClk;
    int colDat;
    int colLat;
    int rowA[4];
    int rowLe;
    int rowEn;
};

extern const BoardPins kPins;

const char* boardModelName();
const char* boardChipName();
bool        boardHasPmSensor();

// Short id derived from the factory MAC, e.g. "a1b2c3".
void boardDeviceId(char* out, size_t outSize);

void boardInit();
