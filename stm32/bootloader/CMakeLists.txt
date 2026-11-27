cmake_minimum_required(VERSION 3.22)

#
# CAN bootloader for the NUCLEO-H723ZG. Lives in flash sector 0 (0x08000000,
# 128 KB). Bare metal, HAL from ../Drivers by relative path, shared protocol
# code from ../../common/blproto.
#
#   cmake --preset Release && cmake --build --preset Release
#   -> build/Release/can_boot.elf
#

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
endif()

set(CMAKE_PROJECT_NAME can_boot)
set(CMAKE_EXPORT_COMPILE_COMMANDS TRUE)

project(${CMAKE_PROJECT_NAME})
message("Build type: " ${CMAKE_BUILD_TYPE})

enable_language(C ASM)

# CAN node ID this bootloader answers to (0..15). Override with
#   cmake --preset Release -DBL_NODE_ID=2
set(BL_NODE_ID 1 CACHE STRING "Bootloader CAN node ID (0..15)")

set(DRIVERS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../Drivers)
set(HAL_SRC_DIR ${DRIVERS_DIR}/STM32H7xx_HAL_Driver/Src)
set(BLPROTO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../common/blproto)

add_executable(${CMAKE_PROJECT_NAME})

target_sources(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/startup_stm32h723xx.s
    ${CMAKE_CURRENT_SOURCE_DIR}/src/main.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/flash_glue.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/hal_msp.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/stm32h7xx_it.c
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system_stm32h7xx.c
    ${BLPROTO_DIR}/blproto.c
    ${BLPROTO_DIR}/bl_core.c
    ${HAL_SRC_DIR}/stm32h7xx_hal.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_cortex.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_fdcan.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_flash.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_flash_ex.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_gpio.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_pwr.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_pwr_ex.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_rcc.c
    ${HAL_SRC_DIR}/stm32h7xx_hal_rcc_ex.c
)

target_include_directories(${CMAKE_PROJECT_NAME} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${DRIVERS_DIR}/STM32H7xx_HAL_Driver/Inc
    ${DRIVERS_DIR}/STM32H7xx_HAL_Driver/Inc/Legacy
    ${DRIVERS_DIR}/CMSIS/Device/ST/STM32H7xx/Include
    ${DRIVERS_DIR}/CMSIS/Include
    ${BLPROTO_DIR}
)

target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE
    USE_PWR_LDO_SUPPLY
    USE_HAL_DRIVER
    STM32H723xx
    BL_NODE_ID=${BL_NODE_ID}
)

# The app's flags (-Wall) plus -Werror, C sources only.
target_compile_options(${CMAKE_PROJECT_NAME} PRIVATE $<$<COMPILE_LANGUAGE:C>:-Werror>)

set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES
    ADDITIONAL_CLEAN_FILES ${CMAKE_PROJECT_NAME}.map
    LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/STM32H723XG_BOOT.ld
)

list(REMOVE_ITEM CMAKE_C_IMPLICIT_LINK_LIBRARIES ob)

target_link_libraries(${CMAKE_PROJECT_NAME} ${TOOLCHAIN_LINK_LIBRARIES})
