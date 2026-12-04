#include "sensors.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "state.h"

static const char* TAG = "sensors";

static constexpr uart_port_t kS8Port = UART_NUM_1;
// ESP32-C5/C6 expose two UART controllers, so the PMS shares UART0. The
// console on both chips is USB Serial/JTAG by default, which keeps UART0 free.
static constexpr uart_port_t kPmPort = UART_NUM_0;

static SensorData s_data;
static SemaphoreHandle_t s_s8Lock = nullptr;

static uint8_t s_shtAddr = 0;
static uint8_t s_shtType = 0;   // 3 = SHT3x, 2 = SHT2x
static bool    s_adcOk = false;
static adc_oneshot_unit_handle_t s_adc = nullptr;
static adc_channel_t s_adcCh = ADC_CHANNEL_0;

static uint8_t  s_pmBuf[128];
static int      s_pmLen = 0;

static uint32_t nowMs() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// ---------------------------------------------------------------------------
// CRC helpers
// ---------------------------------------------------------------------------
static uint16_t crcModbus(const uint8_t* p, int len) {
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 1) {
                crc = (crc >> 1) ^ 0xA001;
            } else {
                crc >>= 1;
            }
        }
    }
    return crc;
}

static uint8_t crc8Sht(const uint8_t* data, int len) {
    uint8_t crc = 0xFF;
    for (int i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

// ---------------------------------------------------------------------------
// Bit-banged I2C (SHT3x / SHT2x on the original sensor pads)
// ---------------------------------------------------------------------------
static inline void i2cDelay() { esp_rom_delay_us(5); }
static inline void scl(int v) { gpio_set_level((gpio_num_t)kPins.i2cScl, v); }
static inline void sdaDrive(int v) {
    gpio_set_direction((gpio_num_t)kPins.i2cSda, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)kPins.i2cSda, v);
}
static inline void sdaRelease() {
    gpio_set_direction((gpio_num_t)kPins.i2cSda, GPIO_MODE_INPUT);
}
static inline int sdaRead() {
    return gpio_get_level((gpio_num_t)kPins.i2cSda);
}

static void i2cStart() {
    sdaRelease();
    scl(1);
    i2cDelay();
    sdaDrive(0);
    i2cDelay();
    scl(0);
}

static void i2cStop() {
    sdaDrive(0);
    i2cDelay();
    scl(1);
    i2cDelay();
    sdaRelease();
    i2cDelay();
}

static bool i2cWriteByte(uint8_t v) {
    for (int i = 7; i >= 0; --i) {
        sdaDrive((v >> i) & 1);
        i2cDelay();
        scl(1);
        i2cDelay();
        scl(0);
    }
    sdaRelease();
    i2cDelay();
    scl(1);
    i2cDelay();
    const bool ack = (sdaRead() == 0);
    scl(0);
    return ack;
}

static uint8_t i2cReadByte(bool ack) {
    uint8_t v = 0;
    sdaRelease();
    for (int i = 0; i < 8; ++i) {
        scl(1);
        i2cDelay();
        v = (uint8_t)((v << 1) | (sdaRead() & 1));
        scl(0);
        i2cDelay();
    }
    if (ack) sdaDrive(0);
    else sdaRelease();
    i2cDelay();
    scl(1);
    i2cDelay();
    scl(0);
    sdaRelease();
    return v;
}

static bool i2cProbe(uint8_t addr) {
    i2cStart();
    const bool ok = i2cWriteByte((uint8_t)(addr << 1));
    i2cStop();
    return ok;
}

static bool sht3xRead(float& tempC, float& rh) {
    uint8_t cmd[2] = {0x24, 0x00};   // single shot, high repeatability
    i2cStart();
    if (!i2cWriteByte((uint8_t)(s_shtAddr << 1))) { i2cStop(); return false; }
    if (!i2cWriteByte(cmd[0])) { i2cStop(); return false; }
    if (!i2cWriteByte(cmd[1])) { i2cStop(); return false; }
    i2cStop();

    vTaskDelay(pdMS_TO_TICKS(20));

    uint8_t d[6] = {0};
    i2cStart();
    if (!i2cWriteByte((uint8_t)((s_shtAddr << 1) | 1))) { i2cStop(); return false; }
    for (int i = 0; i < 5; ++i) d[i] = i2cReadByte(true);
    d[5] = i2cReadByte(false);
    i2cStop();

    if (crc8Sht(d, 2) != d[2] || crc8Sht(d + 3, 2) != d[5]) return false;

    const uint16_t rawT = (uint16_t)((d[0] << 8) | d[1]);
    const uint16_t rawH = (uint16_t)((d[3] << 8) | d[4]);
    tempC = -45.0f + 175.0f * (float)rawT / 65535.0f;
    rh = 100.0f * (float)rawH / 65535.0f;
    return true;
}

static bool sht2xRead(float& tempC, float& rh) {
    uint8_t cmd = 0xF3;              // measure T, hold master
    i2cStart();
    if (!i2cWriteByte((uint8_t)(s_shtAddr << 1))) { i2cStop(); return false; }
    if (!i2cWriteByte(cmd)) { i2cStop(); return false; }
    i2cStop();

    vTaskDelay(pdMS_TO_TICKS(85));

    uint8_t d[3] = {0};
    i2cStart();
    if (!i2cWriteByte((uint8_t)((s_shtAddr << 1) | 1))) { i2cStop(); return false; }
    d[0] = i2cReadByte(true);
    d[1] = i2cReadByte(true);
    d[2] = i2cReadByte(false);
    i2cStop();

    if (crc8Sht(d, 2) != d[2]) return false;

    const uint16_t rawT = (uint16_t)((d[0] << 8) | d[1]) & 0xFFFC;
    tempC = -46.85f + 175.72f * (float)rawT / 65536.0f;
    rh = 0.0f;
    return true;
}

static void shtReadOnce() {
    if (s_shtAddr == 0) return;

    float t = 0, h = 0;
    bool ok = false;
    if (s_shtType == 3) {
        ok = sht3xRead(t, h);
    } else {
        uint8_t cmd = 0xF5;          // measure RH, hold master
        i2cStart();
        if (i2cWriteByte((uint8_t)(s_shtAddr << 1)) && i2cWriteByte(cmd)) {
            i2cStop();
            vTaskDelay(pdMS_TO_TICKS(85));
            uint8_t d[3] = {0};
            i2cStart();
            if (i2cWriteByte((uint8_t)((s_shtAddr << 1) | 1))) {
                d[0] = i2cReadByte(true);
                d[1] = i2cReadByte(true);
                d[2] = i2cReadByte(false);
                if (crc8Sht(d, 2) == d[2]) {
                    const uint16_t rawH = (uint16_t)((d[0] << 8) | d[1]) & 0xFFFC;
                    h = -6.0f + 125.0f * (float)rawH / 65536.0f;
                    ok = true;
                }
            }
            i2cStop();
        } else {
            i2cStop();
        }
        if (ok) {
            float t2 = 0, h2 = 0;
            if (sht2xRead(t2, h2)) t = t2;
        }
    }

    if (!ok) {
        ESP_LOGW(TAG, "SHT read failed");
        return;
    }

    const Settings set = stateGetSettings();
    s_data.tempC = t + set.tempOffset;
    s_data.rh = h + set.humOffset;
    s_data.tempOk = true;
    s_data.humOk = (h > 0.0f);
}

// ---------------------------------------------------------------------------
// SenseAir S8 (Modbus RTU, 9600 8N1)
// ---------------------------------------------------------------------------
static void s8Init() {
    uart_config_t cfg = {};
    cfg.baud_rate = 9600;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;

    ESP_ERROR_CHECK(uart_driver_install(kS8Port, 512, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_param_config(kS8Port, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(kS8Port, kPins.s8Tx, kPins.s8Rx,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static bool s8Transaction(const uint8_t* req, size_t reqLen,
                          uint8_t* resp, size_t respLen, int timeoutMs) {
    if (xSemaphoreTake(s_s8Lock, pdMS_TO_TICKS(1000)) != pdTRUE) return false;

    uart_flush_input(kS8Port);
    uart_write_bytes(kS8Port, req, reqLen);
    const int n = uart_read_bytes(kS8Port, resp, respLen, pdMS_TO_TICKS(timeoutMs));

    xSemaphoreGive(s_s8Lock);
    return n == (int)respLen;
}

static void s8ReadCo2() {
    uint8_t req[8] = {0xFE, 0x04, 0x00, 0x03, 0x00, 0x01, 0, 0};
    const uint16_t crc = crcModbus(req, 6);
    req[6] = (uint8_t)(crc & 0xFF);
    req[7] = (uint8_t)(crc >> 8);

    uint8_t resp[7] = {0};
    if (!s8Transaction(req, sizeof(req), resp, sizeof(resp), 400)) {
        ESP_LOGW(TAG, "S8 timeout");
        return;
    }
    if (resp[0] != 0xFE || resp[1] != 0x04 || resp[2] != 0x02) return;

    const uint16_t crcResp = (uint16_t)(resp[5] | (resp[6] << 8));
    if (crcModbus(resp, 5) != crcResp) return;

    s_data.co2 = (resp[3] << 8) | resp[4];
    s_data.co2Ok = (s_data.co2 > 0);
}

bool sensorsCo2Zero() {
    uint8_t req[8] = {0xFE, 0x06, 0x00, 0x00, 0x00, 0x00, 0, 0};
    const uint16_t crc = crcModbus(req, 6);
    req[6] = (uint8_t)(crc & 0xFF);
    req[7] = (uint8_t)(crc >> 8);

    uint8_t resp[8] = {0};
    const bool ok = s8Transaction(req, sizeof(req), resp, sizeof(resp), 500);
    ESP_LOGW(TAG, "S8 zero calibration sent, ack=%d", ok ? 1 : 0);
    return ok;
}

// ---------------------------------------------------------------------------
// Plantower PMS x003 (1S only)
// ---------------------------------------------------------------------------
static void pmsInit() {
    if (!boardHasPmSensor()) return;

    uart_config_t cfg = {};
    cfg.baud_rate = 9600;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;

    ESP_ERROR_CHECK(uart_driver_install(kPmPort, 1024, 0, 0, nullptr, 0));
    ESP_ERROR_CHECK(uart_param_config(kPmPort, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(kPmPort, kPins.pmsTx, kPins.pmsRx,
                                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static bool pmsParseFrame(const uint8_t* f, int* pm1, int* pm25, int* pm10) {
    if (f[0] != 0x42 || f[1] != 0x4D) return false;
    const int len = (f[2] << 8) | f[3];
    if (len != 28) return false;

    int sum = 0;
    for (int i = 0; i < 30; ++i) sum += f[i];
    const int frameSum = (f[30] << 8) | f[31];
    if (sum != frameSum) return false;

    *pm1 = (f[16] << 8) | f[17];    // atmospheric environment
    *pm25 = (f[18] << 8) | f[19];
    *pm10 = (f[20] << 8) | f[21];
    return true;
}

static void pmsPoll() {
    if (!boardHasPmSensor()) return;

    uint8_t tmp[64];
    const int n = uart_read_bytes(kPmPort, tmp, sizeof(tmp), 0);
    if (n > 0) {
        if (s_pmLen + n > (int)sizeof(s_pmBuf)) s_pmLen = 0;
        memcpy(s_pmBuf + s_pmLen, tmp, n);
        s_pmLen += n;
    }

    while (s_pmLen >= 32) {
        int start = -1;
        for (int i = 0; i + 1 < s_pmLen; ++i) {
            if (s_pmBuf[i] == 0x42 && s_pmBuf[i + 1] == 0x4D) {
                start = i;
                break;
            }
        }
        if (start < 0) {
            s_pmLen = 0;
            return;
        }
        if (start > 0) {
            memmove(s_pmBuf, s_pmBuf + start, s_pmLen - start);
            s_pmLen -= start;
        }
        if (s_pmLen < 32) return;

        int pm1 = 0, pm25 = 0, pm10 = 0;
        if (pmsParseFrame(s_pmBuf, &pm1, &pm25, &pm10)) {
            const Settings set = stateGetSettings();
            s_data.pm1 = pm1 + set.pmOffset;
            s_data.pm25 = pm25 + set.pmOffset;
            s_data.pm10 = pm10 + set.pmOffset;
            if (s_data.pm1 < 0) s_data.pm1 = 0;
            if (s_data.pm25 < 0) s_data.pm25 = 0;
            if (s_data.pm10 < 0) s_data.pm10 = 0;
            s_data.pmOk = true;
            memmove(s_pmBuf, s_pmBuf + 32, s_pmLen - 32);
            s_pmLen -= 32;
        } else {
            memmove(s_pmBuf, s_pmBuf + 1, s_pmLen - 1);
            s_pmLen -= 1;
        }
    }
}

// ---------------------------------------------------------------------------
// Battery (ADC with 2:1 divider)
// ---------------------------------------------------------------------------
static void adcInit() {
    adc_unit_t unit = ADC_UNIT_1;
    esp_err_t err = adc_oneshot_io_to_channel(kPins.batAdc, &unit, &s_adcCh);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "battery pin is not an ADC input");
        return;
    }

    adc_oneshot_unit_init_cfg_t ucfg = {};
    ucfg.unit_id = unit;
    if (adc_oneshot_new_unit(&ucfg, &s_adc) != ESP_OK) return;

    adc_oneshot_chan_cfg_t ccfg = {};
    ccfg.atten = ADC_ATTEN_DB_12;
    ccfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_oneshot_config_channel(s_adc, s_adcCh, &ccfg) != ESP_OK) return;

    s_adcOk = true;
}

static int battPercent(float v) {
    struct Point { float v; int p; };
    static const Point curve[] = {
        {3.00f, 0}, {3.30f, 10}, {3.50f, 25}, {3.70f, 50},
        {3.85f, 70}, {4.00f, 85}, {4.20f, 100},
    };
    if (v <= curve[0].v) return 0;
    if (v >= curve[6].v) return 100;
    for (int i = 1; i < 7; ++i) {
        if (v <= curve[i].v) {
            const float span = curve[i].v - curve[i - 1].v;
            const float k = (v - curve[i - 1].v) / span;
            return curve[i - 1].p + (int)((curve[i].p - curve[i - 1].p) * k);
        }
    }
    return 0;
}

static void battRead() {
    if (!s_adcOk) return;

    int raw = 0;
    if (adc_oneshot_read(s_adc, s_adcCh, &raw) != ESP_OK) return;

    const float v = (float)raw * 3.3f / 4095.0f * 2.0f;   // 2:1 divider
    s_data.battV = v;
    s_data.battPct = battPercent(v);
    s_data.battOk = true;
}

// ---------------------------------------------------------------------------
// Task
// ---------------------------------------------------------------------------
static void publish() {
    s_data.updatedMs = nowMs();
    stateSetSensors(s_data);
}

static void sensorsTask(void*) {
    uint32_t tick = 0;

    for (;;) {
        if (boardHasPmSensor()) {
            pmsPoll();
            if (s_data.pmOk) publish();
        }

        if (tick % 2 == 0) {
            shtReadOnce();
            publish();
        }
        if (tick % 20 == 0) {
            s8ReadCo2();
            battRead();
            publish();
        }

        ++tick;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void sensorsInit() {
    s_s8Lock = xSemaphoreCreateMutex();
    configASSERT(s_s8Lock);

    gpio_config_t io = {};
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    io.pin_bit_mask = (1ULL << kPins.i2cSda);
    ESP_ERROR_CHECK(gpio_config(&io));

    gpio_config_t so = {};
    so.mode = GPIO_MODE_OUTPUT;
    so.pull_up_en = GPIO_PULLUP_ENABLE;
    so.pull_down_en = GPIO_PULLDOWN_DISABLE;
    so.intr_type = GPIO_INTR_DISABLE;
    so.pin_bit_mask = (1ULL << kPins.i2cScl);
    ESP_ERROR_CHECK(gpio_config(&so));
    scl(1);

    if (i2cProbe(0x44)) {
        s_shtAddr = 0x44;
        s_shtType = 3;
        ESP_LOGI(TAG, "SHT3x found at 0x44");
    } else if (i2cProbe(0x40)) {
        s_shtAddr = 0x40;
        s_shtType = 2;
        ESP_LOGI(TAG, "SHT2x found at 0x40");
    } else {
        ESP_LOGW(TAG, "no SHT sensor detected, temperature/humidity unavailable");
    }

    s8Init();
    pmsInit();
    adcInit();
}

void sensorsStart() {
    xTaskCreatePinnedToCore(sensorsTask, "sensors", 5120, nullptr, 4, nullptr, 0);
}
