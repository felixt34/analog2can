# Analog to CAN firmware. Pick a target and a car with the presets:
#   cmake --preset nucleo_f446-rush && cmake --build --preset nucleo_f446-rush
cmake_minimum_required(VERSION 3.21)
project(analog2can C ASM)

set(TARGET_BOARD nucleo_f446 CACHE STRING "nucleo_f446 or board_u535")
set(CAR rush CACHE STRING "Settings file: config/config_<CAR>.c")
option(NUCLEO_MONITORS "Battery and 5 V monitor dividers are wired to the Nucleo" OFF)

# ST's drivers, pinned to exact releases. The first configure downloads them.
include(FetchContent)
set(FETCHCONTENT_QUIET OFF)
function(st_source name repo tag)
    FetchContent_Declare(${name} GIT_REPOSITORY https://github.com/STMicroelectronics/${repo}.git
                         GIT_TAG ${tag} GIT_SHALLOW TRUE SOURCE_SUBDIR none)
    FetchContent_MakeAvailable(${name})
    set(${name}_dir ${${name}_SOURCE_DIR} PARENT_SCOPE)
endfunction()

st_source(cmsis_core cmsis-core v5.9.0_20250520)
if(TARGET_BOARD STREQUAL "nucleo_f446")
    set(family f4)
    set(define STM32F446xx)
    set(startup startup_stm32f446xx.s)
    set(cpu -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard)
    st_source(cmsis_device cmsis_device_f4 v2.6.9)
    st_source(hal stm32f4xx-hal-driver v1.8.6)
    set(hal_parts adc can)
elseif(TARGET_BOARD STREQUAL "board_u535")
    set(family u5)
    set(define STM32U535xx)
    set(startup startup_stm32u535xx.s)
    set(cpu -mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard)
    st_source(cmsis_device cmsis_device_u5 v1.4.3)
    st_source(hal stm32u5xx-hal-driver v1.6.3)
    set(hal_parts adc adc_ex fdcan icache)
else()
    message(FATAL_ERROR "Unknown TARGET_BOARD ${TARGET_BOARD}")
endif()

set(hal_sources ${hal_dir}/Src/stm32${family}xx_hal.c)
foreach(part cortex rcc rcc_ex pwr pwr_ex flash flash_ex gpio dma dma_ex iwdg ${hal_parts})
    list(APPEND hal_sources ${hal_dir}/Src/stm32${family}xx_hal_${part}.c)
endforeach()

# ST's code is built without warnings, ours with all of them.
add_library(st OBJECT ${hal_sources}
    ${cmsis_device_dir}/Source/Templates/system_stm32${family}xx.c
    ${cmsis_device_dir}/Source/Templates/gcc/${startup})
target_include_directories(st SYSTEM PUBLIC ${hal_dir}/Inc ${cmsis_device_dir}/Include
                           ${cmsis_core_dir}/Include)
target_include_directories(st PUBLIC bsp/${TARGET_BOARD})
target_compile_definitions(st PUBLIC ${define} USE_HAL_DRIVER)
target_compile_options(st PUBLIC ${cpu} -ffunction-sections -fdata-sections PRIVATE -w)

file(GLOB app_sources CONFIGURE_DEPENDS app/*.c)
add_executable(analog2can ${app_sources} config/config_${CAR}.c bsp/main.c bsp/${TARGET_BOARD}/bsp.c)
set_target_properties(analog2can PROPERTIES
    C_STANDARD 11 SUFFIX .elf OUTPUT_NAME analog2can-${TARGET_BOARD}-${CAR}
    LINK_DEPENDS ${CMAKE_SOURCE_DIR}/bsp/${TARGET_BOARD}/flash.ld)
target_include_directories(analog2can PRIVATE app bsp)
target_compile_definitions(analog2can PRIVATE NUCLEO_MONITORS=$<BOOL:${NUCLEO_MONITORS}>)
target_compile_options(analog2can PRIVATE -Wall -Wextra -Wdouble-promotion)
target_link_libraries(analog2can PRIVATE st m)
target_link_options(analog2can PRIVATE ${cpu} -nostartfiles --specs=nano.specs
    -T${CMAKE_SOURCE_DIR}/bsp/${TARGET_BOARD}/flash.ld
    -Wl,--gc-sections -Wl,--print-memory-usage -Wl,--no-warn-rwx-segments)
add_custom_command(TARGET analog2can POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:analog2can>
            $<TARGET_FILE_DIR:analog2can>/analog2can-${TARGET_BOARD}-${CAR}.bin)
