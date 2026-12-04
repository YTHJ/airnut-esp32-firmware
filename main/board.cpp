#include "board.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "sdkconfig.h"

static const char* TAG = "board";

// Pin maps are built with plain assignments instead of C++20 designated
// initializers so the file also builds with older gnu++17 toolchains.
static BoardPins makePins() {
    BoardPins p{};

#if AIRNUT_IS_1S
    // -----------------------------------------------------------------------
    // Airnut 1S : STM32F407 + HT1632C 24x16, SenseAir S8-0053, Plantower PM.
    // The numbers below are a *proposal* for an ESP32-C5/C6 devkit wired to
    // the original board. Verify them against your own harness first.
    // -----------------------------------------------------------------------
    p.irL = 0;
    p.irR = 1;
    p.batAdc = 2;
    p.i2cSda = 3;
    p.i2cScl = 4;

    p.s8Tx = 10;
    p.s8Rx = 11;

    p.pmsTx = 18;
    p.pmsRx = 19;

    p.htCs1 = 5;
    p.htCs2 = 6;
    p.htWr = 7;
    p.htData = 8;

    p.colClk = p.colDat = p.colLat = -1;
    p.rowA[0] = p.rowA[1] = p.rowA[2] = p.rowA[3] = -1;
    p.rowLe = p.rowEn = -1;
#else
    // -----------------------------------------------------------------------
    // Airnut gen1 : STM32F103VBT6 + 74HC4514 row decoder + SC6617S column
    // driver. SC6617S has no public datasheet; the firmware assumes a 3-wire
    // (clock/data/latch) constant-current sink chain, which is the only way
    // 24 columns fit on an ESP32-C5/C6. See docs/HARDWARE.md before wiring.
    // -----------------------------------------------------------------------
    p.irL = 0;
    p.irR = 1;
    p.batAdc = 2;
    p.i2cSda = 3;
    p.i2cScl = 4;

    p.s8Tx = 10;
    p.s8Rx = 11;

    p.pmsTx = p.pmsRx = -1;

    p.htCs1 = p.htCs2 = p.htWr = p.htData = -1;

    p.colClk = 5;
    p.colDat = 6;
    p.colLat = 7;
    p.rowA[0] = 18;
    p.rowA[1] = 19;
    p.rowA[2] = 20;
    p.rowA[3] = 21;
    p.rowLe = 22;
    p.rowEn = 23;
#endif

    return p;
}

const BoardPins kPins = makePins();

const char* boardModelName() {
#if AIRNUT_IS_1S
    return "1S";
#else
    return "gen1";
#endif
}

const char* boardChipName() {
#if defined(CONFIG_IDF_TARGET_ESP32C5)
    return "ESP32-C5";
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
    return "ESP32-C6";
#else
    return "ESP32";
#endif
}

bool boardHasPmSensor() {
    return kPins.pmsRx >= 0;
}

void boardDeviceId(char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, outSize, "%02x%02x%02x", mac[3], mac[4], mac[5]);
}

void boardInit() {
    gpio_config_t io{};
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_ANYEDGE;
    io.pin_bit_mask = (1ULL << kPins.irL) | (1ULL << kPins.irR);
    ESP_ERROR_CHECK(gpio_config(&io));

    ESP_LOGI(TAG, "model=%s chip=%s", boardModelName(), boardChipName());
}
