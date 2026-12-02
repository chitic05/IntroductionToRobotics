# This file was automatically generated for projects
# without default 'CMakeLists.txt' file.

FILE(GLOB_RECURSE app_sources CMAKE_CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.cpp)

idf_component_register(
    SRCS ${app_sources}
    INCLUDE_DIRS "../include"
    REQUIRES esp_driver_gpio esp_driver_i2c esp_adc esp_timer freertos nvs_flash esp_driver_ledc
)