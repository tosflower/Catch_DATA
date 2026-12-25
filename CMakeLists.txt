cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET esp32s3)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig.local")
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.local")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(car_s3)

