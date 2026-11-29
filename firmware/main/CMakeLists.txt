# Optional prerecorded dialogue: missing clips remain recoverable at runtime.
set(aruka_audio_files "")
set(aruka_audio_header "/* Generated optional embedded dialogue table. */\n#pragma once\n")
foreach(clip ask thanks next last reminder repeat wish_ready wish_granted satisfied)
    set(asset "voice/audio/clips/${clip}.wav")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${asset}")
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

idf_component_register(SRCS "firmware.c"
    "expression/expression.c"
    "voice/voice.c"
    "voice/audio/audio_player.c"
    "behavior/behavior.c"
                    EMBED_FILES ${aruka_audio_files}
                    INCLUDE_DIRS "." "${CMAKE_CURRENT_BINARY_DIR}"
                    "expression"
                    "voice"
                    "behavior"
                    )
