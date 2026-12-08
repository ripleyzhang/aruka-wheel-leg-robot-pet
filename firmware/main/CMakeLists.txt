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
