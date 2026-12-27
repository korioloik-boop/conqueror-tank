# The Python wrapper stages the existing sketch (.ino as C++) and its modules.
file(GLOB sketch_sources "*.cpp" "*.c")
idf_component_register(SRCS ${sketch_sources} INCLUDE_DIRS "."
    REQUIRES app_trace esp_http_server esp_timer esp_psram json mbedtls nvs_flash)
