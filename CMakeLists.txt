cmake_minimum_required(VERSION 3.16)

# Airnut dual-model firmware.
# Select the machine at configure time:
#   idf.py -DAIRNUT_MODEL=GEN1 -DIDF_TARGET=esp32c6 build
#   idf.py -DAIRNUT_MODEL=1S   -DIDF_TARGET=esp32c5 build
if(NOT DEFINED AIRNUT_MODEL)
    set(AIRNUT_MODEL "GEN1")
endif()
if(NOT AIRNUT_MODEL STREQUAL "GEN1" AND NOT AIRNUT_MODEL STREQUAL "1S")
    message(FATAL_ERROR "AIRNUT_MODEL must be GEN1 or 1S (got '${AIRNUT_MODEL}')")
endif()
message(STATUS "Airnut model: ${AIRNUT_MODEL}, target: ${IDF_TARGET}")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(airnut)
