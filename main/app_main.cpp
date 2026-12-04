#include "board.h"
#include "display.h"
#include "esp_log.h"
#include "esp_system.h"
#include "gesture.h"
#include "ha_mqtt.h"
#include "sensors.h"
#include "state.h"
#include "web_server.h"
#include "wifi_mgr.h"

static const char* TAG = "app";

// One physical IR pair does double duty:
//   * any accepted edge  -> proximity presence (wakes the panel, HA occupancy)
//   * left/right crossing -> page swipe
//   * both sides < 130 ms -> tap (next page)
static void onGesture(Gesture g, bool presence) {
    statePatchProximity(presence);
    if (presence) {
        displayWake();
    }

    // Push the proximity / availability change to Home Assistant right away
    // instead of waiting for the 5 s state tick.
    haMqttPublishNow();

    if (g == Gesture::None) {
        return;
    }

    const char* name = gestureName(g);
    statePatchGesture(name);
    haMqttPublishGesture(name);

    switch (g) {
        case Gesture::Left:
            displayNextPage(-1);
            break;
        case Gesture::Right:
        case Gesture::Tap:
            displayNextPage(+1);
            break;
        default:
            break;
    }
    ESP_LOGI(TAG, "gesture %s (presence=%d)", name, presence ? 1 : 0);
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Airnut firmware %s | model %s | chip %s",
             AIRNUT_FW_VERSION, boardModelName(), boardChipName());

    stateInit();       // NVS + persisted config
    boardInit();       // GPIO directions, IR inputs

    displayInit();     // panel backend (HT1632C or 74HC4514 + serial columns)
    sensorsInit();     // SHT3x/SHT2x, S8, PMS, battery ADC
    gestureInit(onGesture);

    wifiInit();        // station or first-boot AP
    webServerInit();   // http://airnut.local / 192.168.4.1
    haMqttInit();      // no-op until MQTT is configured

    displayStart();
    displayWake();     // show data for 15 s after boot, then follow proximity
    sensorsStart();
    wifiStart();

    ESP_LOGI(TAG, "boot complete, free heap %u",
             (unsigned)esp_get_free_heap_size());
}
