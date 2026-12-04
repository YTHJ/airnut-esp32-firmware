#include "gesture.h"

#include "board.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "state.h"

static const char* TAG = "gesture";

struct IrEvent {
    uint8_t  side;   // 0 = left, 1 = right
    uint32_t ms;
};

static QueueHandle_t s_queue = nullptr;
static GestureCallback s_cb = nullptr;

static bool     s_presence = false;
static uint32_t s_lastPresenceMs = 0;

static uint32_t nowMs() {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void IRAM_ATTR irIsr(void* arg) {
    IrEvent e;
    e.side = (uint8_t)(uintptr_t)arg;
    e.ms = (uint32_t)(esp_timer_get_time() / 1000);
    BaseType_t hp = pdFALSE;
    xQueueSendFromISR(s_queue, &e, &hp);
    portYIELD_FROM_ISR(hp);
}

static void emit(Gesture g, bool presence) {
    if (s_cb) s_cb(g, presence);
}

const char* gestureName(Gesture g) {
    switch (g) {
        case Gesture::Left:  return "left";
        case Gesture::Right: return "right";
        case Gesture::Tap:   return "tap";
        default:             return "none";
    }
}

static void gestureTask(void*) {
    Settings set = stateGetSettings();

    uint32_t lastEdgeMs[2] = {0, 0};   // per-side debounce (sensitivity)
    uint32_t lastSideMs[2] = {0, 0};   // last edge per side, for tap/swipe
    bool pending = false;
    uint8_t pendingSide = 0;
    uint32_t pendingMs = 0;

    for (;;) {
        set = stateGetSettings();

        IrEvent e;
        while (xQueueReceive(s_queue, &e, 0) == pdTRUE) {
            const uint32_t now = e.ms;

            // Debounce acts as the "sensitivity" control:
            //   low = 350 ms, medium = 120 ms, high = 40 ms.
            // It is applied per side so a real left-right swipe is not blocked.
            const uint32_t debounce =
                (set.proxSens == 0) ? 350u : (set.proxSens == 1 ? 120u : 40u);
            if (now - lastEdgeMs[e.side] < debounce) continue;
            lastEdgeMs[e.side] = now;

            // Any accepted edge means somebody is in front of the sensor.
            if (!s_presence) {
                s_presence = true;
                s_lastPresenceMs = now;
                ESP_LOGI(TAG, "proximity ON");
                emit(Gesture::None, true);
            } else {
                s_lastPresenceMs = now;
            }

            // ---- gestures ------------------------------------------------
            if (set.gestureEnabled) {
                if (lastSideMs[1 - e.side] != 0 &&
                    now - lastSideMs[1 - e.side] < 130) {
                    lastSideMs[0] = lastSideMs[1] = 0;
                    pending = false;
                    emit(Gesture::Tap, true);
                    continue;
                }

                if (pending && pendingSide != e.side && now - pendingMs < 450) {
                    Gesture g = (pendingSide == 0) ? Gesture::Right : Gesture::Left;
                    if (set.gestureInvert) {
                        g = (g == Gesture::Left) ? Gesture::Right : Gesture::Left;
                    }
                    pending = false;
                    lastSideMs[0] = lastSideMs[1] = 0;
                    emit(g, true);
                    continue;
                }

                pending = true;
                pendingSide = e.side;
                pendingMs = now;
                lastSideMs[e.side] = now;
            }
        }

        // presence hold
        const uint32_t now = nowMs();
        if (s_presence && now - s_lastPresenceMs > (uint32_t)set.proxHoldSec * 1000u) {
            s_presence = false;
            ESP_LOGI(TAG, "proximity OFF");
            emit(Gesture::None, false);
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void gestureInit(GestureCallback cb) {
    s_cb = cb;
    s_queue = xQueueCreate(16, sizeof(IrEvent));
    configASSERT(s_queue);

    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t)kPins.irL, irIsr,
                                         (void*)(uintptr_t)0));
    ESP_ERROR_CHECK(gpio_isr_handler_add((gpio_num_t)kPins.irR, irIsr,
                                         (void*)(uintptr_t)1));

    xTaskCreatePinnedToCore(gestureTask, "gesture", 4096, nullptr, 6, nullptr, 0);
    ESP_LOGI(TAG, "IR gesture/proximity ready (L=%d R=%d)", kPins.irL, kPins.irR);
}
