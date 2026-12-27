cmake_minimum_required(VERSION 3.16)
# Build the SDK and the sketch together; never modify Arduino's prebuilt SDK.
set(IDF_TARGET esp32s3)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(conqueror-systemview)
# Match the regular ESP32-S3 Arduino FQBN's USB selection and PSRAM define.
idf_component_get_property(arduino_lib espressif__arduino-esp32 COMPONENT_LIB)
target_compile_definitions(${arduino_lib} PUBLIC BOARD_HAS_PSRAM ARDUINO_USB_MODE=1
    ARDUINO_USB_CDC_ON_BOOT=0 ARDUINO_USB_MSC_ON_BOOT=0 ARDUINO_USB_DFU_ON_BOOT=0)
# Arduino 3.2.1's selective WiFi/Network targets rely on transitive IDF
# dependencies of other Arduino libraries. Declare them here instead of
# modifying any installed/managed component files.
target_link_libraries(${arduino_lib} PUBLIC idf::esp_wifi idf::esp_netif idf::esp_event
    idf::espressif__network_provisioning)
