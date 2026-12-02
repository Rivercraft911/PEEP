cmake_minimum_required(VERSION 3.23)
project(peep C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXECUTABLE_SUFFIX .elf)

option(PEEP_OTA "Build the OTA loader and relocated application" OFF)

set(MCU_FLAGS -mcpu=cortex-m0 -mthumb)
set(DEVICE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/cmsis-device-f0)
set(CORE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/cmsis-core)
set(TINYUSB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/vendor/tinyusb)
set(LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/linker/stm32f042g6.ld)
set(STARTUP_SOURCES
  src/runtime.c
  ${DEVICE_DIR}/Source/Templates/system_stm32f0xx.c
  ${DEVICE_DIR}/Source/Templates/gcc/startup_stm32f042x6.s
)

function(configure_firmware target)
  target_compile_definitions(${target} PRIVATE STM32F042x6)
  target_include_directories(${target} PRIVATE
    include
    ${DEVICE_DIR}/Include
    ${CORE_DIR}/CMSIS/Core/Include
  )
  target_compile_options(${target} PRIVATE
    ${MCU_FLAGS}
    -ffunction-sections
    -fdata-sections
    -fno-common
    -Wall
    -Wextra
    -Werror
  )
  target_link_options(${target} PRIVATE
    ${MCU_FLAGS}
    -nostartfiles
    --specs=nano.specs
    --specs=nosys.specs
    -Wl,--gc-sections
    -Wl,-Map,$<TARGET_FILE_DIR:${target}>/$<TARGET_FILE_BASE_NAME:${target}>.map
  )
  set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS ${LINKER_SCRIPT})
endfunction()

add_executable(peep
  src/app.c
  src/board.c
  src/hid_ascii.c
  src/ir_trigger.c
  src/macro.c
  src/main.c
  src/trigger_gate.c
  src/usb_descriptors.c
  src/usb_keyboard.c
  ${STARTUP_SOURCES}
  ${TINYUSB_DIR}/src/tusb.c
  ${TINYUSB_DIR}/src/common/tusb_fifo.c
  ${TINYUSB_DIR}/src/device/usbd.c
  ${TINYUSB_DIR}/src/class/hid/hid_device.c
  ${TINYUSB_DIR}/src/portable/st/stm32_fsdev/dcd_stm32_fsdev.c
  ${TINYUSB_DIR}/src/portable/st/stm32_fsdev/fsdev_common.c
)

configure_firmware(peep)
target_compile_definitions(peep PRIVATE CFG_TUSB_MCU=OPT_MCU_STM32F0)
target_include_directories(peep SYSTEM PRIVATE ${TINYUSB_DIR}/src)
if(PEEP_OTA)
  set_target_properties(peep PROPERTIES OUTPUT_NAME peep-app)
  target_compile_definitions(peep PRIVATE PEEP_OTA_APPLICATION)
  target_compile_options(peep PRIVATE -Os)
  target_link_options(peep PRIVATE -Wl,--defsym=__ota_application=1)

  add_executable(peep-loader
    ota/loader.c
    ota/blake2s.c
    ota/ir_wire.c
    ota/ota.c
    ${STARTUP_SOURCES}
  )
  configure_firmware(peep-loader)
  target_compile_options(peep-loader PRIVATE -Os -flto)
  target_link_options(peep-loader PRIVATE -Os -flto -Wl,--defsym=__ota_loader=1 -T${LINKER_SCRIPT})
  add_custom_command(TARGET peep-loader POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary --gap-fill 0xff --pad-to 0x08001800
            $<TARGET_FILE:peep-loader> $<TARGET_FILE_DIR:peep-loader>/peep-loader.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:peep-loader>
    VERBATIM
  )
else()
  target_sources(peep PRIVATE src/dfu_runtime.c ${TINYUSB_DIR}/src/class/dfu/dfu_rt_device.c)
  target_compile_options(peep PRIVATE
    $<$<CONFIG:Debug>:-Og;-g3>
    $<$<NOT:$<CONFIG:Debug>>:-Os>
  )
endif()

target_link_options(peep PRIVATE -T${LINKER_SCRIPT})

add_custom_command(TARGET peep POST_BUILD
  COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:peep> $<TARGET_FILE_DIR:peep>/$<TARGET_FILE_BASE_NAME:peep>.bin
  COMMAND ${CMAKE_OBJCOPY} -O ihex $<TARGET_FILE:peep> $<TARGET_FILE_DIR:peep>/$<TARGET_FILE_BASE_NAME:peep>.hex
  COMMAND ${CMAKE_SIZE} $<TARGET_FILE:peep>
  VERBATIM
)
