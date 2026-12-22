# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE INTERNAL "")

unset(PICO_PLATFORM CACHE)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.2.0)
set(toolchainVersion 14_2_Rel1)
set(picotoolVersion 2.2.0-a4)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()

if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/../cmake/shared.cmake")
    set(PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")
else()
    set(PROJECT_ROOT "${CMAKE_SOURCE_DIR}")
endif()
# ====================================================================================
# The board must be known before the SDK is imported (it selects the RP2350 platform and the CYW43 Wi-Fi support)
if(EXISTS "${CMAKE_SOURCE_DIR}/cmake/config.cmake")
    include("${CMAKE_SOURCE_DIR}/cmake/config.cmake")
endif()
if(NOT DEFINED PICO_BOARD)
    set(PICO_BOARD pico2_w CACHE INTERNAL "")
endif()

# I2C pins of the MPU-6050 (I2C0 by default on GP4/GP5; the board header only sets them if not defined)
if(DEFINED SMARTGUARD_I2C_SDA_PIN AND DEFINED SMARTGUARD_I2C_SCL_PIN)
    add_compile_definitions(
        PICO_DEFAULT_I2C_SDA_PIN=${SMARTGUARD_I2C_SDA_PIN}
        PICO_DEFAULT_I2C_SCL_PIN=${SMARTGUARD_I2C_SCL_PIN}
    )
endif()

# Pull in Raspberry Pi Pico SDK (must be before project)
include("${CMAKE_SOURCE_DIR}/pico_sdk_import.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/shared_pico.cmake")
#

# Add subdirectories
add_subdirectory("${CMAKE_SOURCE_DIR}/lib/smart_guard_core")
add_subdirectory("${CMAKE_SOURCE_DIR}/lib/smart_guard_pico")
# On the Pico, the hardware-independent core uses the SDK's timer for DeltaTime (PICO_BOARD is defined by it)
target_link_libraries(smart_guard_core PUBLIC pico_time)

# Enable warning flags
include("${CMAKE_SOURCE_DIR}/cmake/warnings.cmake")
add_cxx_warnings(smart_guard)
add_cxx_warnings(smart_guard_core)
add_cxx_warnings(smart_guard_pico)

add_compile_definitions(
    TF_LITE_STATIC_MEMORY
    TF_LITE_DISABLE_X86_NEON
    TFLITE_DISABLE_RUY
)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

set(PROJECT_NAME smart_guard)
project(${PROJECT_NAME} C CXX ASM)
new_exe(${PROJECT_NAME} src include main.cpp)
target_link_pico_libraries(${PROJECT_NAME})
target_link_libraries(${PROJECT_NAME} PUBLIC
    smart_guard_core
    smart_guard_pico
)
# Link-test build: a scripted movement replaces the IMU, to test the MQTT link to the HMI without the sensor
option(SMARTGUARD_LINK_TEST "Synthetic IMU for end-to-end link tests" OFF)
if(SMARTGUARD_LINK_TEST)
    target_compile_definitions(${PROJECT_NAME} PRIVATE SMARTGUARD_LINK_TEST=1)
endif()
new_pico_program(${PROJECT_NAME} "smart_guard" "0.1")

# Generate PIO header
pico_generate_pio_header(${PROJECT_NAME} ${CMAKE_CURRENT_LIST_DIR}/smart_guard.pio)
