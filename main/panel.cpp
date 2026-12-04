#include "panel.h"

#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"

static const char* TAG = "panel";

#if AIRNUT_IS_1S
// ===========================================================================
// 1S : HT1632C, 24x16 monochrome, two chips (rows 0-7 / 8-15), 3-wire bus.
//
// The RAM mapping below (6 nibbles per row, 48 addresses per chip) is the
// common arrangement for 24-column HT1632 modules. It is UNVERIFIED on the
// Airnut 1S board - if the picture is scrambled, adjust kAddrStride and the
// nibble bit order first.
// ===========================================================================

static constexpr int kAddrStride = 6;   // nibbles per row (24 / 4)

static inline void csLow(int cs)  { gpio_set_level((gpio_num_t)cs, 0); }
static inline void csHigh(int cs) { gpio_set_level((gpio_num_t)cs, 1); }

static void htSendBit(int bit) {
    gpio_set_level((gpio_num_t)kPins.htData, bit ? 1 : 0);
    esp_rom_delay_us(1);
    gpio_set_level((gpio_num_t)kPins.htWr, 0);
    esp_rom_delay_us(1);
    gpio_set_level((gpio_num_t)kPins.htWr, 1);
    esp_rom_delay_us(1);
}

static void htSend(int value, int bits) {
    for (int i = bits - 1; i >= 0; --i) {
        htSendBit((value >> i) & 1);
    }
}

static void htCommand(int cs, uint8_t cmd) {
    csLow(cs);
    htSend(0b100, 3);   // command ID
    htSend(cmd, 8);
    htSend(0, 1);
    csHigh(cs);
}

static void htWriteNibble(int cs, uint8_t addr, uint8_t nibble) {
    csLow(cs);
    htSend(0b101, 3);   // write ID
    htSend(addr, 7);
    htSend(nibble & 0x0F, 4);
    csHigh(cs);
}

esp_err_t panelInit() {
    gpio_config_t io{};
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    io.pin_bit_mask = (1ULL << kPins.htCs1) | (1ULL << kPins.htCs2) |
                      (1ULL << kPins.htWr) | (1ULL << kPins.htData);
    ESP_ERROR_CHECK(gpio_config(&io));

    gpio_set_level((gpio_num_t)kPins.htCs1, 1);
    gpio_set_level((gpio_num_t)kPins.htCs2, 1);
    gpio_set_level((gpio_num_t)kPins.htWr, 1);
    gpio_set_level((gpio_num_t)kPins.htData, 0);

    int chips[2] = {kPins.htCs1, kPins.htCs2};
    for (int i = 0; i < 2; ++i) {
        htCommand(chips[i], 0x01);      // SYS_EN
        htCommand(chips[i], 0x20);      // COM_OPTION: 8 commons
        htCommand(chips[i], 0x03);      // LED_ON
        htCommand(chips[i], 0xAF);      // PWM duty = 15
    }

    ESP_LOGI(TAG, "HT1632C panel ready (24x16, 2 chips)");
    return ESP_OK;
}

void panelShow(const FrameBuffer fb, uint8_t brightness, bool on) {
    static bool s_on = false;
    static uint8_t s_bright = 0xFF;

    int chips[2] = {kPins.htCs1, kPins.htCs2};

    if (!on || brightness == 0) {
        if (s_on) {
            for (int i = 0; i < 2; ++i) htCommand(chips[i], 0x02);  // LED_OFF
            s_on = false;
        }
        return;
    }

    if (!s_on) {
        for (int i = 0; i < 2; ++i) htCommand(chips[i], 0x03);
        s_on = true;
        s_bright = 0xFF;
    }
    if (brightness != s_bright) {
        uint8_t duty = 0xA0 | (brightness & 0x0F);
        for (int i = 0; i < 2; ++i) htCommand(chips[i], duty);
        s_bright = brightness;
    }

    for (int chip = 0; chip < 2; ++chip) {
        for (int row = 0; row < 8; ++row) {
            const int y = chip * 8 + row;
            for (int n = 0; n < kAddrStride; ++n) {
                uint8_t nibble = 0;
                for (int k = 0; k < 4; ++k) {
                    const int x = n * 4 + k;
                    if (fb[y][x] >= 8) nibble |= (uint8_t)(1u << (3 - k));
                }
                htWriteNibble(chips[chip], (uint8_t)(row * kAddrStride + n), nibble);
            }
        }
    }
}

#else
// ===========================================================================
// gen1 : 74HC4514 row decoder + serial column driver, 8 kHz row ISR with
// 4-bit temporal dithering (500 Hz frame, 16 brightness steps).
//
// Column order and row polarity are assumptions, see docs/HARDWARE.md.
// ===========================================================================

static FrameBuffer s_buf[2];
static volatile int s_active = 0;
static volatile bool s_on = false;
static volatile uint8_t s_bright = 8;
static volatile int s_row = 0;
static volatile int s_dither = 0;

static gptimer_handle_t s_timer = nullptr;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static inline void wr(int pin, int level) {
    gpio_set_level((gpio_num_t)pin, level);
}

static bool IRAM_ATTR onRowTick(gptimer_handle_t, const gptimer_alarm_event_data_t*, void*) {
    if (!s_on) {
        wr(kPins.rowEn, 1);   // blank
        return false;
    }

    const int r = s_row;
    const int d = s_dither;
    const uint8_t b = s_bright;
    const FrameBuffer& fb = s_buf[s_active];

    wr(kPins.rowEn, 1);       // blank before switching row

    // Shift 24 columns, column 0 first.
    for (int c = 0; c < 24; ++c) {
        const bool lit = ((int)fb[r][c] * b) > (d * 15);
        wr(kPins.colDat, lit ? 1 : 0);
        wr(kPins.colClk, 1);
        wr(kPins.colClk, 0);
    }

    wr(kPins.colLat, 1);
    wr(kPins.colLat, 0);

    for (int i = 0; i < 4; ++i) {
        wr(kPins.rowA[i], (r >> i) & 1);
    }
    wr(kPins.rowLe, 1);
    wr(kPins.rowLe, 0);

    wr(kPins.rowEn, 0);       // unblank

    int row = s_row + 1;
    int dither = s_dither;
    if (row >= 16) {
        row = 0;
        dither = (dither + 1) & 0x0F;
    }
    s_row = row;
    s_dither = dither;
    return false;
}

esp_err_t panelInit() {
    gpio_config_t io{};
    io.mode = GPIO_MODE_OUTPUT;
    io.pull_up_en = GPIO_PULLUP_DISABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;

    uint64_t mask = (1ULL << kPins.colClk) | (1ULL << kPins.colDat) |
                    (1ULL << kPins.colLat) | (1ULL << kPins.rowLe) |
                    (1ULL << kPins.rowEn);
    for (int i = 0; i < 4; ++i) mask |= (1ULL << kPins.rowA[i]);
    io.pin_bit_mask = mask;
    ESP_ERROR_CHECK(gpio_config(&io));

    wr(kPins.rowEn, 1);
    wr(kPins.colClk, 0);
    wr(kPins.colDat, 0);
    wr(kPins.colLat, 0);
    wr(kPins.rowLe, 0);

    gptimer_config_t tc = {};
    tc.clk_src = GPTIMER_CLK_SRC_DEFAULT;
    tc.direction = GPTIMER_COUNT_UP;
    tc.resolution_hz = 1000000;      // 1 tick = 1 us
    ESP_ERROR_CHECK(gptimer_new_timer(&tc, &s_timer));

    gptimer_alarm_config_t ac = {};
    ac.alarm_count = 125;            // 8 kHz
    ac.reload_count = 0;
    ac.flags.auto_reload_on_alarm = true;
    ESP_ERROR_CHECK(gptimer_set_alarm_action(s_timer, &ac));

    gptimer_event_callbacks_t cbs = {};
    cbs.on_alarm = onRowTick;
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(s_timer, &cbs, nullptr));

    ESP_ERROR_CHECK(gptimer_enable(s_timer));
    ESP_ERROR_CHECK(gptimer_start(s_timer));

    ESP_LOGI(TAG, "4514 scan backend running at 8 kHz (500 Hz frame)");
    return ESP_OK;
}

void panelShow(const FrameBuffer fb, uint8_t brightness, bool on) {
    const int back = 1 - s_active;
    memcpy(s_buf[back], fb, sizeof(FrameBuffer));

    portENTER_CRITICAL(&s_mux);
    s_active = back;
    s_bright = brightness;
    s_on = on;
    portEXIT_CRITICAL(&s_mux);
}
#endif
