#include "display.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "font5x7.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "panel.h"
#include "state.h"

static const char* TAG = "display";

static constexpr int kPages = 5;
static const char* kPageNames[kPages] = {"temp", "hum", "co2", "pm25", "batt"};

static FrameBuffer s_fb;
static volatile int s_page = 0;
static volatile uint32_t s_manualUntilMs = 0;
static uint32_t s_lastCycleMs = 0;

static uint32_t nowMs() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void fbClear() {
    memset(s_fb, 0, sizeof(s_fb));
}

// Draw a 5x7 string; sy stretches every font row to sy panel rows.
static void drawText(int x, int y, const char* text, int sy) {
    for (const char* p = text; *p; ++p) {
        const uint8_t* g = font5x7(*p);
        for (int c = 0; c < 5; ++c) {
            for (int r = 0; r < 7; ++r) {
                if ((g[c] >> r) & 1) {
                    for (int k = 0; k < sy; ++k) {
                        const int px = x + c;
                        const int py = y + r * sy + k;
                        if (px >= 0 && px < 24 && py >= 0 && py < 16) {
                            s_fb[py][px] = 15;
                        }
                    }
                }
            }
        }
        x += 6;
    }
}

static void drawCentered(const char* text, int y, int sy) {
    const int w = (int)strlen(text) * 6 - 1;
    int x = (24 - w) / 2;
    if (x < 0) x = 0;
    drawText(x, y, text, sy);
}

static void drawPageIndicator(int page) {
    for (int i = 0; i < kPages; ++i) {
        const int x = 4 + i * 4;
        s_fb[15][x] = (i == page) ? 15 : 3;
    }
}

static const char* pageValue(int page, const SensorData& d, char* buf, size_t len) {
    switch (page) {
        case 0:
            if (!d.tempOk) return "--";
            snprintf(buf, len, "%.1f", d.tempC);
            break;
        case 1:
            if (!d.humOk) return "--";
            snprintf(buf, len, "%.1f", d.rh);
            break;
        case 2:
            if (!d.co2Ok) return "--";
            snprintf(buf, len, "%d", d.co2);
            break;
        case 3:
            if (!d.pmOk) return "--";
            snprintf(buf, len, "%03d", d.pm25 > 999 ? 999 : d.pm25);
            break;
        default:
            if (!d.battOk) return "--";
            snprintf(buf, len, "%d", d.battPct);
            break;
    }
    return buf;
}

static void render(const SensorData& d) {
    fbClear();
    const int page = s_page % kPages;

    char buf[12] = {0};
    const char* text = pageValue(page, d, buf, sizeof(buf));

    // Values are 3-4 characters wide; 5x7 font stretched to 14 rows fills the
    // 16-row panel just like the original firmware.
    drawCentered(text, 1, 2);
    drawPageIndicator(page);
}

static void displayTask(void*) {
    Settings lastSet{};
    SensorData lastData{};
    uint32_t lastDraw = 0;
    bool lastActive = false;

    s_lastCycleMs = nowMs();

    for (;;) {
        const Settings set = stateGetSettings();
        const SensorData d = stateGetSensors();
        const RuntimeState rt = stateGetRuntime();
        const uint32_t now = nowMs();

        const bool manual = (int32_t)(s_manualUntilMs - now) > 0;
        const bool active = !set.proxWake || rt.proximity || manual;

        // Keep the dwell timer fresh while the panel sleeps, so waking up
        // always shows the current page for a full cycle instead of jumping.
        if (!active) {
            s_lastCycleMs = now;
        }

        if (set.autoCycle && active &&
            (now - s_lastCycleMs) >= (uint32_t)set.cycleSec * 1000u) {
            s_lastCycleMs = now;
            s_page = (s_page + 1) % kPages;
            statePatchPage(s_page);
        }
        if (!set.autoCycle) {
            s_lastCycleMs = now;
        }

        const bool settingsChanged =
            memcmp(&lastSet, &set, sizeof(Settings)) != 0;
        const bool dataChanged =
            memcmp(&lastData, &d, sizeof(SensorData)) != 0;

        if (active && (settingsChanged || dataChanged || !lastActive ||
                       (now - lastDraw) > 500)) {
            render(d);
            panelShow(s_fb, set.brightness, true);
            lastDraw = now;
            lastSet = set;
            lastData = d;
        } else if (!active && lastActive) {
            panelShow(s_fb, 0, false);
        }
        lastActive = active;

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void displayInit() {
    ESP_ERROR_CHECK(panelInit());
}

void displayStart() {
    xTaskCreatePinnedToCore(displayTask, "display", 4096, nullptr, 5, nullptr, 0);
    ESP_LOGI(TAG, "display task started, %d pages", kPages);
}

void displayWake() {
    s_manualUntilMs = nowMs() + 15000;
}

void displaySetPage(int page) {
    if (page < 0) page = 0;
    s_page = page % kPages;
    s_manualUntilMs = nowMs() + 15000;
    statePatchPage(s_page);
}

int displayGetPage() {
    return s_page % kPages;
}

void displayNextPage(int dir) {
    s_page = (s_page + (dir >= 0 ? 1 : kPages - 1)) % kPages;
    s_manualUntilMs = nowMs() + 15000;
    statePatchPage(s_page);
    ESP_LOGI(TAG, "page -> %s", kPageNames[s_page]);
}
