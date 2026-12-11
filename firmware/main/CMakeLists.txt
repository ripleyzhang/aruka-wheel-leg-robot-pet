# Explicit factory-app build for local component tests.
if(ARUKA_SERVO_DIRECT_BENCH)
    idf_component_register(SRCS "explore/servo_direct_bench.c"
        REQUIRES esp_driver_gpio esp_driver_ledc esp_driver_usb_serial_jtag esp_timer vfs)
    if(ARUKA_SERVO_CALIBRATION_BENCH)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_SERVO_CALIBRATION_BENCH=1)
        if(ARUKA_SERVO_1200_SPAN)
            target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_SERVO_1200_SPAN=1)
        endif()
    endif()
    return()
endif()

if(ARUKA_COMPONENT_BENCH)
    idf_component_register(SRCS "explore/pca9685_bench.c" "explore/tof.c"
                                "motor/component_bench_motor.c"
        REQUIRES espressif__esp-box-3 rjrp44__vl53l5cx
                 esp_driver_gpio esp_driver_i2c esp_driver_ledc esp_driver_usb_serial_jtag esp_timer)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_COMPONENT_BENCH=1)
    return()
endif()

if(ARUKA_PCA9685_BENCH)
    idf_component_register(SRCS "explore/pca9685_bench.c"
        REQUIRES espressif__esp-box-3 esp_driver_i2c esp_driver_usb_serial_jtag esp_timer)
    return()
endif()

# Optional prerecorded dialogue: missing clips remain recoverable at runtime.
set(aruka_audio_files "")
set(aruka_audio_header "/* Generated optional embedded dialogue table. */\n#pragma once\n")
foreach(clip ask thanks next last reminder repeat wish_ready wish_granted satisfied)
    set(asset "voice/audio/clips/${clip}.wav")
    if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${asset}")
        list(APPEND aruka_audio_files "${asset}")
        string(APPEND aruka_audio_header
            "extern const uint8_t ${clip}_start[] asm(\"_binary_${clip}_wav_start\");\n"
            "extern const uint8_t ${clip}_end[] asm(\"_binary_${clip}_wav_end\");\n"
            "#define ARUKA_ASSET_${clip} {\"${clip}.wav\", ${clip}_start, ${clip}_end}\n")
    else()
        message(STATUS "Aruka dialogue clip unavailable: ${asset}")
        string(APPEND aruka_audio_header
            "#define ARUKA_ASSET_${clip} {\"${clip}.wav\", NULL, NULL}\n")
    endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/aruka_audio_assets.h" "${aruka_audio_header}")

# Keep local network credentials out of source control. Track the ignored header
# as a configure dependency so creating/editing it after the first build also
# regenerates the build-tree copy and recompiles network.c.
set(aruka_net_config_source "${CMAKE_CURRENT_SOURCE_DIR}/net_config.h")
set(aruka_net_config_build "${CMAKE_CURRENT_BINARY_DIR}/net_config.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${aruka_net_config_source}")
if(EXISTS "${aruka_net_config_source}")
    configure_file("${aruka_net_config_source}" "${aruka_net_config_build}" COPYONLY)
else()
    file(WRITE "${aruka_net_config_build}"
        "#pragma once\n"
        "#define ARUKA_WIFI_SSID \"\"\n"
        "#define ARUKA_WIFI_PASSWORD \"\"\n"
        "#define ARUKA_API_BASE_URL \"\"\n"
        "#define ARUKA_DEVICE_TOKEN \"\"\n")
endif()

if(CONFIG_ARUKA_TOF_BENCH)
    set(aruka_tof_source "explore/tof.c")
endif()

if(CONFIG_ARUKA_MOTOR_BENCH)
    set(aruka_motor_source "motor/motor_bench.c")
endif()

if(CONFIG_ARUKA_CAMERA_BENCH OR CONFIG_ARUKA_VISION_BENCH)
    set(aruka_vision_source "explore/vision.cpp")
endif()

idf_component_register(SRCS "firmware.c"
    "network/network.c"
    "network/voice_api.c"
    ${aruka_tof_source}
    ${aruka_motor_source}
    ${aruka_vision_source}
    "mode_manager/mode_manager.c"
    "system/diagnostics.c"
    "expression/expression.c"
    "voice/voice.c"
    "audio/audio_player.c"
    "audio/board_codec.c"
    "behavior/behavior.c"
                    EMBED_FILES ${aruka_audio_files}
                    REQUIRES esp_app_format esp_driver_gpio esp_driver_ledc esp_timer esp_wifi esp_event esp_netif nvs_flash esp_http_client mbedtls lwip espressif__cjson
                    INCLUDE_DIRS "." "${CMAKE_CURRENT_BINARY_DIR}"
                    "network"
                    "expression"
                    "voice"
                    "behavior"
                    )

# ESP-SR enables ESP-DL operator stripping. Add the YOLO graph's requirements
# to that same build rather than relying on the speech model's operator list.
if(CONFIG_ARUKA_VISION_BENCH)
    idf_component_get_property(aruka_espdl_dir espressif__esp-dl COMPONENT_DIR)
    include("${aruka_espdl_dir}/cmake/compile_register.cmake")
    esp_dl_compile_add_yml("${CMAKE_CURRENT_LIST_DIR}/explore/yolo11n-s3-compile-req.yml")
    if(ARUKA_VISION_TIMING_LCD OR ARUKA_VISION_BOTTLE_BENCH OR ARUKA_VISION_PAN_SEARCH)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_VISION_TIMING_LCD=1)
    endif()
    if(ARUKA_VISION_BOTTLE_BENCH OR ARUKA_VISION_PAN_SEARCH)
        if(ARUKA_U2_STATIC_IMAGE)
            message(FATAL_ERROR "ARUKA_VISION_BOTTLE_BENCH requires a live camera")
        endif()
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_VISION_BOTTLE_BENCH=1)
    endif()
    if(ARUKA_VISION_PSRAM_PARAMS)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_VISION_PSRAM_PARAMS=1)
    endif()
    if(ARUKA_VISION_PAN_SEARCH)
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_VISION_PAN_SEARCH=1)
        set(ARUKA_PAN_POSITIONS_US "1000;1500;2000" CACHE STRING
            "Three, five, or six Pan pulse widths in increasing order")
        list(LENGTH ARUKA_PAN_POSITIONS_US aruka_pan_position_count)
        if(NOT aruka_pan_position_count EQUAL 3 AND NOT aruka_pan_position_count EQUAL 5 AND
           NOT aruka_pan_position_count EQUAL 6)
            message(FATAL_ERROR "ARUKA_PAN_POSITIONS_US requires three, five, or six pulse widths")
        endif()
        set(aruka_previous_pulse 499)
        foreach(aruka_pan_pulse IN LISTS ARUKA_PAN_POSITIONS_US)
            if(NOT aruka_pan_pulse MATCHES "^[1-9][0-9][0-9][0-9]?$" OR
               aruka_pan_pulse LESS_EQUAL aruka_previous_pulse OR aruka_pan_pulse GREATER 2500)
                message(FATAL_ERROR "ARUKA_PAN_POSITIONS_US must be strictly increasing integers from 500 to 2500")
            endif()
            set(aruka_previous_pulse ${aruka_pan_pulse})
        endforeach()
        string(REPLACE ";" "," aruka_pan_positions "${ARUKA_PAN_POSITIONS_US}")
        target_compile_definitions(${COMPONENT_LIB} PRIVATE "ARUKA_PAN_POSITIONS_US=${aruka_pan_positions}")
    endif()
endif()

# A private 320x240 JPEG can be embedded for detector-only validation.
if(CONFIG_ARUKA_VISION_BENCH AND ARUKA_U2_STATIC_IMAGE)
    get_filename_component(aruka_static_name "${ARUKA_U2_STATIC_IMAGE}" NAME)
    if(NOT aruka_static_name STREQUAL "u2_static.jpg" OR NOT EXISTS "${ARUKA_U2_STATIC_IMAGE}")
        message(FATAL_ERROR "ARUKA_U2_STATIC_IMAGE must point to an existing u2_static.jpg")
    endif()
    target_add_binary_data(${COMPONENT_LIB} "${ARUKA_U2_STATIC_IMAGE}" BINARY)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ARUKA_U2_STATIC_IMAGE=1)
endif()
