set(RR2_PROFILE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")

file(GLOB RR2_GENERATED CONFIGURE_DEPENDS "${RR2_PROFILE_DIR}/generated/*.cpp")
if(RR2_GENERATED)
    list(LENGTH RR2_GENERATED RR2_GENERATED_COUNT)
    message(STATUS "rr2: ${RR2_GENERATED_COUNT} generated AOT units")
    if(MSVC)
        if(PSPRECOMP_GENERATED_OPT_LEVEL STREQUAL "0")
            set(RR2_GENERATED_OPTIONS "/Od;/bigobj")
        else()
            set(RR2_GENERATED_OPTIONS "/O${PSPRECOMP_GENERATED_OPT_LEVEL};/Ob0;/bigobj")
        endif()
    else()
        set(RR2_GENERATED_OPTIONS "-O${PSPRECOMP_GENERATED_OPT_LEVEL};-g0")
    endif()
    set_source_files_properties(${RR2_GENERATED} PROPERTIES COMPILE_OPTIONS "${RR2_GENERATED_OPTIONS}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${RR2_GENERATED})
else()
    message(STATUS "rr2: no generated AOT units; run profiles/rr2/scripts/generate.sh")
    set(RR2_GENERATED host/generated_stub.cpp)
endif()

option(RR2_RENDERER "Build the Vulkan renderer" ON)
option(RR2_FETCH_SDL3 "Download and build SDL3 via FetchContent if system SDL3 is not found" ON)
set(RR2_RENDERER_SOURCES)
if(RR2_RENDERER)
    find_package(SDL3 QUIET)
    if(NOT SDL3_FOUND AND RR2_FETCH_SDL3)
        include(FetchContent)
        set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
        set(SDL_TESTS OFF CACHE BOOL "" FORCE)
        set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
        set(SDL_SHARED ON CACHE BOOL "" FORCE)
        set(SDL_STATIC OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            SDL3
            URL https://github.com/libsdl-org/SDL/releases/download/release-3.2.10/SDL3-3.2.10.tar.gz
            URL_HASH SHA256=f87be7b4dec66db4098e9c167b2aa34e2ca10aeb5443bdde95ae03185ed513e0
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
        message(STATUS "rr2: system SDL3 not found; fetching SDL3 3.2.10 via FetchContent")
        FetchContent_MakeAvailable(SDL3)
        if(TARGET SDL3::SDL3)
            set(SDL3_FOUND TRUE)
        endif()
    endif()
    find_package(Vulkan QUIET)
    find_program(RR2_GLSLANG NAMES glslangValidator glslang)
    if(SDL3_FOUND AND Vulkan_FOUND AND RR2_GLSLANG)
        set(RR2_SHADER_INC "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders/ge_shaders.inc")
        set(RR2_SHADERS
            "kGeVertexShader=${RR2_PROFILE_DIR}/host/gpu/shaders/ge.vert"
            "kGeRawVertexShader=GE_RAW_VERTICES@${RR2_PROFILE_DIR}/host/gpu/shaders/ge.vert"
            "kGeCheckVertexShader=GE_RAW_VERTICES,GE_CHECK_DECODE@${RR2_PROFILE_DIR}/host/gpu/shaders/ge.vert"
            "kGeFragmentShader=${RR2_PROFILE_DIR}/host/gpu/shaders/ge.frag"
            "kGeFragmentShaderPlain=GE_NO_SPECIALIZATION@${RR2_PROFILE_DIR}/host/gpu/shaders/ge.frag"
            "kGeFragmentShaderPlainAlphaFree=GE_NO_SPECIALIZATION,GE_NO_ALPHA_TEST@${RR2_PROFILE_DIR}/host/gpu/shaders/ge.frag")
        set(RR2_SHADER_SOURCES ${RR2_SHADERS})
        list(TRANSFORM RR2_SHADER_SOURCES REPLACE "^[A-Za-z]+=([A-Z_,]+@)?" "")
        list(REMOVE_DUPLICATES RR2_SHADER_SOURCES)
        add_custom_command(
            OUTPUT "${RR2_SHADER_INC}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders"
            COMMAND python3 "${RR2_PROFILE_DIR}/tools/embed_shaders.py" "${RR2_GLSLANG}" "${RR2_SHADER_INC}"
                    ${RR2_SHADERS}
            DEPENDS ${RR2_SHADER_SOURCES}
                    "${RR2_PROFILE_DIR}/tools/embed_shaders.py"
            COMMENT "Compiling GE shaders to SPIR-V")
        add_custom_target(rr2_shaders DEPENDS "${RR2_SHADER_INC}")
        set(RR2_RENDERER_SOURCES
            host/gpu/descriptor_pools.cpp
            host/gpu/device_report.cpp
            host/gpu/frame_interpolation.cpp
            host/gpu/frame_pacing.cpp
            host/gpu/replacement_textures.cpp
            host/gpu/mmpx.cpp
            host/gpu/ui_textures.cpp
            host/gpu/vulkan_renderer.cpp
            host/input/gamepad_devices.cpp
            host/ui/bindings_editor.cpp
            host/ui/controllers_screen.cpp
            host/ui/file_browser.cpp
            host/ui/font_menu.cpp
            host/ui/input_script.cpp
            host/ui/layer.cpp
            host/ui/menu.cpp
            host/ui/combat_overlay.cpp
            host/ui/layered_armor_screen.cpp
            host/ui/mods_screen.cpp
            host/ui/save_screen.cpp
            host/ui/setup_screens.cpp
            host/ui/text_input.cpp
            host/ui/touch_editor.cpp
            host/ui/hud_editor.cpp
            host/ui/touch_overlay.cpp
            host/ui/touch_adaptive.cpp
            host/ui/texture_pack_screen.cpp
            host/ui/translation_screen.cpp
            host/ui/widgets.cpp
            third_party/imgui/imgui.cpp
            third_party/imgui/imgui_draw.cpp
            third_party/imgui/imgui_tables.cpp
            third_party/imgui/imgui_widgets.cpp
            third_party/imgui/backends/imgui_impl_sdl3.cpp
            third_party/imgui/backends/imgui_impl_vulkan.cpp)
        message(STATUS "rr2: Vulkan renderer enabled")
    else()
        message(STATUS "rr2: renderer disabled (SDL3, Vulkan or glslang not found)")
        set(RR2_RENDERER OFF)
    endif()
endif()

set(RR2_VERSION_HEADER "${CMAKE_CURRENT_BINARY_DIR}/generated_version/yakumo_version.hpp")
add_custom_target(rr2_version
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -DOUTPUT=${RR2_VERSION_HEADER}
            -P "${RR2_PROFILE_DIR}/tools/write_version.cmake"
    BYPRODUCTS "${RR2_VERSION_HEADER}"
    COMMENT "Checking the build version")

set(MHP3RD_PROFILE_DIR "${RR2_PROFILE_DIR}")
include("${RR2_PROFILE_DIR}/cmake/FFmpeg.cmake")

set(RR2_HOST_SOURCES
    host/app_paths.cpp
    host/audio/atrac_decoder.cpp
    host/movie/avc_decoder.cpp
    host/movie/psmf_demuxer.cpp
    host/audio/audio_sink.cpp
    host/audio/sas_core.cpp
    host/camera_probe.cpp
    host/camera/camera_input.cpp
    host/camera/game_aspect.cpp
    host/camera/game_camera.cpp
    host/camera/lock_on.cpp
    host/camera/free_camera.cpp
    host/gpu/game_hud.cpp
    host/gpu/hud_layout.cpp
    host/gpu/hud_packets.cpp
    host/gpu/ge_state.cpp
    host/gpu/texture_decode.cpp
    host/input/bindings.cpp
    host/input/chords.cpp
    host/input/presets.cpp
    host/input/gamepad_mapping.cpp
    host/input/adaptive_attack.cpp
    host/input/touch_adaptive.cpp
    host/input/touch_geometry.cpp
    host/input/touch_action.cpp
    host/input/touch_controls.cpp
    host/gpu/texture_pack.cpp
    host/gpu/texture_pack_import.cpp
    host/gpu/screenshot.cpp
    host/perf/frame_stats.cpp
    host/perf/perf_overlay.cpp
    host/platform/utf8_path.cpp
    host/overlays.cpp
    host/mhp3rd_profile.cpp
    host/kernel/kernel.cpp
    host/kernel/load_trace.cpp
    host/kernel/fast_loading.cpp
    host/kernel/fast_forward.cpp
    host/kernel/fast_forward_switch.cpp
    host/kernel/load_detector.cpp
    host/kernel/iso_image.cpp
    host/hle/hle_common.cpp
    host/hle/hle_threadman.cpp
    host/hle/hle_sysmem.cpp
    host/hle/hle_io.cpp
    host/hle/hle_system.cpp
    host/hle/hle_media.cpp
    host/audio/guest_pcm.cpp
    host/hle/hle_atrac.cpp
    host/hle/hle_mpeg.cpp
    host/fonts/game_font.cpp
    host/hle/hle_font.cpp
    host/hle/hle_utility.cpp
    host/hle/hle_savedata.cpp
    host/hle/hle_adhoc.cpp
    host/adhoc/client.cpp
    host/adhoc/discovery.cpp
    host/adhoc/host.cpp
    host/adhoc/server.cpp
    host/save_data/aes128.cpp
    host/save_data/param_sfo.cpp
    host/save_data/savedata_crypto.cpp
    host/save_data/savedata_store.cpp
    host/save_data/save_transfer.cpp
    host/install/executable_preparation.cpp
    host/install/front_end.cpp
    host/install/installer.cpp
    host/install/installer_dialogs.cpp
    host/install/user_data.cpp
    host/settings/settings.cpp
    host/text/language.cpp
    host/text/translation.cpp
    host/mods/file_overlay.cpp
    host/mods/mod_import.cpp
    host/mods/mod_ini.cpp
    host/mods/mod_library.cpp
    host/mods/mod_session.cpp
    host/mods/mhp3rd_data_bin.cpp
    host/mods/mhp3rd_mod_format.cpp
    host/mods/mhp3rd_mods.cpp
    host/game/monster_state.cpp
    host/game/damage_numbers.cpp
    host/game/damage_hook.cpp
    host/game/audio_settings.cpp
    host/game/guest_ram.cpp
    host/game/game_data.cpp
    host/game/equipment_models.cpp
    host/game/weapon_state.cpp
    host/game/control_context.cpp
    host/game/layered_armor.cpp
    host/game/layered_armor_hook.cpp
    third_party/tiny_aes/aes.c
)
set_source_files_properties(third_party/tiny_aes/aes.c PROPERTIES LANGUAGE CXX)

add_library(rr2_generated OBJECT ${RR2_GENERATED})
target_include_directories(rr2_generated PRIVATE
    "${PROJECT_SOURCE_DIR}/include"
    "${RR2_PROFILE_DIR}/generated")
set_target_properties(rr2_generated PROPERTIES JOB_POOL_COMPILE psprecomp_generated)

add_executable(RidgeRacer2
    host/main.cpp
    ${RR2_HOST_SOURCES}
    ${RR2_RENDERER_SOURCES}
    $<TARGET_OBJECTS:rr2_generated>)

if(RR2_RENDERER)
    add_dependencies(RidgeRacer2 rr2_shaders rr2_version)
    target_compile_definitions(RidgeRacer2 PRIVATE MHP3RD_HAS_RENDERER=1 MHP3RD_HAS_SDL_AUDIO=1 MHP3RD_HAS_SDL=1)
    target_include_directories(RidgeRacer2 PRIVATE
        "${CMAKE_CURRENT_BINARY_DIR}/generated_shaders"
        "${CMAKE_CURRENT_BINARY_DIR}/generated_version"
        "${RR2_PROFILE_DIR}/third_party/imgui")
    target_link_libraries(RidgeRacer2 PRIVATE SDL3::SDL3 Vulkan::Vulkan)
endif()

mhp3rd_use_ffmpeg(RidgeRacer2)
target_include_directories(RidgeRacer2 PRIVATE
    "${RR2_PROFILE_DIR}/host"
    "${RR2_PROFILE_DIR}/third_party"
    "${RR2_PROFILE_DIR}/generated")
target_link_libraries(RidgeRacer2 PRIVATE psprecomp_core ${CMAKE_DL_LIBS})
find_package(Threads REQUIRED)
target_link_libraries(RidgeRacer2 PRIVATE Threads::Threads)

set(RR2_NIDS_CSV "${PROJECT_SOURCE_DIR}/configs/nids.csv")
set(RR2_NIDS_INC "${CMAKE_CURRENT_BINARY_DIR}/generated_nids/nid_table.inc")
add_custom_command(
    OUTPUT "${RR2_NIDS_INC}"
    COMMAND ${CMAKE_COMMAND} -DINPUT=${RR2_NIDS_CSV} -DOUTPUT=${RR2_NIDS_INC}
            -P "${RR2_PROFILE_DIR}/tools/embed_nids.cmake"
    DEPENDS "${RR2_NIDS_CSV}" "${RR2_PROFILE_DIR}/tools/embed_nids.cmake"
    COMMENT "Embedding the NID table")
target_sources(RidgeRacer2 PRIVATE "${RR2_NIDS_INC}")
target_include_directories(RidgeRacer2 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated_nids")

set_property(SOURCE host/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS
    MHP3RD_DEFAULT_GAME_DIR="${RR2_PROFILE_DIR}/game")
set_target_properties(RidgeRacer2 PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    JOB_POOL_COMPILE psprecomp_generated)
