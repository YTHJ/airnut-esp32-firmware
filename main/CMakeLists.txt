set(SRCS
    "app_main.cpp"
    "state.cpp"
    "board.cpp"
    "panel.cpp"
    "display.cpp"
    "sensors.cpp"
    "gesture.cpp"
    "wifi_mgr.cpp"
    "web_server.cpp"
    "ha_mqtt.cpp"
)

idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS "."
    EMBED_FILES "index.html"
)

target_compile_definitions(${COMPONENT_LIB} PUBLIC AIRNUT_MODEL_${AIRNUT_MODEL}=1)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter)
