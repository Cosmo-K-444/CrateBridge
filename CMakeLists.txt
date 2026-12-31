cmake_minimum_required(VERSION 3.20)
project(CrateBridge VERSION 0.1.0 LANGUAGES C CXX)
set(CRATEBRIDGE_VERSION "${PROJECT_VERSION}" CACHE STRING "CrateBridge version string")

if(NOT DEFINED CMAKE_C_COMPILER_LAUNCHER AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(CRATEBRIDGE_CCACHE ccache)
  if(CRATEBRIDGE_CCACHE)
    set(CMAKE_C_COMPILER_LAUNCHER "${CRATEBRIDGE_CCACHE}")
    set(CMAKE_CXX_COMPILER_LAUNCHER "${CRATEBRIDGE_CCACHE}")
  endif()
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CRATEBRIDGE_BUILD_TESTS "Build CrateBridge unit and integration tests" ON)
option(CRATEBRIDGE_ENABLE_SMB2 "Enable libsmb2 SMB2/3 backend" ON)
option(CRATEBRIDGE_ENABLE_AFP_HELPER "Build separate GPL-2.0 AFP helper when Netatalk/netatalk-client is available" OFF)
option(CRATEBRIDGE_ENABLE_LVGL "Build LVGL UI library integration" ON)
option(CRATEBRIDGE_ENABLE_SIGNALSMITH "Enable Signalsmith Stretch warp engine" ON)
option(CRATEBRIDGE_ENABLE_SODIUM "Enable libsodium encrypted vault" ON)
option(CRATEBRIDGE_ENABLE_WEB_COMPANION "Enable local HTTP web companion page" ON)
option(CRATEBRIDGE_BUILD_HEADLESS_APP "Build cratebridge executable" ON)

if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(ALSA QUIET alsa)
    pkg_check_modules(LIBDRM QUIET libdrm)
  endif()
endif()

include(cmake/Dependencies.cmake)

# Core library (no UI shell, no SMB-specific headers leaked upward)
add_library(cratebridge_core STATIC
  src/core/app_updater.cpp
  src/core/error.cpp
  src/core/file_atomic.cpp
  src/core/http_fetch.cpp
  src/core/logger.cpp
  src/core/path_safety.cpp
  src/core/source_registry.cpp
  src/core/settings.cpp
  src/core/settings_bundle.cpp
  src/core/tag_store.cpp
  src/core/fake_source.cpp
  src/local/local_source.cpp
  src/afp/ipc_protocol.cpp
  src/afp/afp_source.cpp
  src/preview/audio_decoder.cpp
  src/preview/resampler.cpp
  src/preview/waveform.cpp
  src/preview/preview_cache.cpp
  src/preview/bpm_key_analyzer.cpp
  src/preview/xpj_target_reader.cpp
  src/preview/warp_engine.cpp
  src/preview/alsa_output.cpp
  src/preview/shm_audio_output.cpp
  src/preview/preview_player.cpp
  src/mpc-files/gzip_inflate.cpp
  src/mpc-files/mpc_inspector.cpp
  src/mpc-files/dependency_resolver.cpp
  src/transfer/transfer_queue.cpp
  src/platform/vault.cpp
  src/platform/control_map.cpp
  src/platform/drm_evdev.cpp
  src/platform/overlay_backend.cpp
  src/platform/screenshot.cpp
  src/platform/rawmidi_input.cpp
  src/platform/web_companion.cpp
  src/vfs/vfs_protocol.cpp
  src/vfs/staging_cache.cpp
  src/kit-builder/kit_builder.cpp
  src/stems/wav_writer.cpp
  src/stems/dsp_separator.cpp
  src/stems/model_manager.cpp
  src/stems/onnx_separator.cpp
  src/stems/stem_pipeline.cpp
)

if(CRATEBRIDGE_ENABLE_SMB2)
  target_sources(cratebridge_core PRIVATE src/smb/smb_source.cpp)
endif()

if(CRATEBRIDGE_ENABLE_LVGL)
  target_sources(cratebridge_core PRIVATE
    src/ui/app_ui.cpp
    src/ui/wingman_display_22.c
    src/ui/wingman_display_44.c
  )
endif()

target_include_directories(cratebridge_core
  PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CRATEBRIDGE_ORT_INCLUDE_DIR}
  PRIVATE
    ${CRATEBRIDGE_EXTRA_INCLUDE_DIRS}
)

target_compile_definitions(cratebridge_core
  PUBLIC
    CRATEBRIDGE_VERSION="${CRATEBRIDGE_VERSION}"
)

if(CRATEBRIDGE_ENABLE_SMB2 AND TARGET smb2)
  target_link_libraries(cratebridge_core PUBLIC smb2)
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBSMB2=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBSMB2=0)
endif()

if(CRATEBRIDGE_ENABLE_SODIUM AND TARGET sodium)
  target_link_libraries(cratebridge_core PUBLIC sodium)
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBSODIUM=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBSODIUM=0)
endif()

if(CRATEBRIDGE_ENABLE_SIGNALSMITH AND CRATEBRIDGE_SIGNALSMITH_INCLUDE_DIR)
  target_include_directories(cratebridge_core PUBLIC
    ${CRATEBRIDGE_SIGNALSMITH_INCLUDE_DIR}
    ${CRATEBRIDGE_SIGNALSMITH_LINEAR_INCLUDE_DIR}
  )
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_SIGNALSMITH=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_SIGNALSMITH=0)
endif()

if(CRATEBRIDGE_ENABLE_LVGL AND TARGET lvgl)
  target_link_libraries(cratebridge_core PUBLIC lvgl)
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LVGL=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LVGL=0)
endif()

if(CRATEBRIDGE_DR_LIBS_DIR)
  target_include_directories(cratebridge_core PRIVATE ${CRATEBRIDGE_DR_LIBS_DIR})
  target_compile_definitions(cratebridge_core PRIVATE CRATEBRIDGE_HAVE_DR_LIBS=1)
else()
  target_compile_definitions(cratebridge_core PRIVATE CRATEBRIDGE_HAVE_DR_LIBS=0)
endif()

if(CRATEBRIDGE_STB_DIR)
  target_include_directories(cratebridge_core PRIVATE ${CRATEBRIDGE_STB_DIR})
  target_compile_definitions(cratebridge_core PRIVATE CRATEBRIDGE_HAVE_STB_VORBIS=1)
else()
  target_compile_definitions(cratebridge_core PRIVATE CRATEBRIDGE_HAVE_STB_VORBIS=0)
endif()

if(TARGET nlohmann_json::nlohmann_json)
  target_link_libraries(cratebridge_core PUBLIC nlohmann_json::nlohmann_json)
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_NLOHMANN_JSON=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_NLOHMANN_JSON=0)
endif()

if(CRATEBRIDGE_ENABLE_WEB_COMPANION AND CRATEBRIDGE_HTTPLIB_DIR)
  target_include_directories(cratebridge_core PRIVATE ${CRATEBRIDGE_HTTPLIB_DIR})
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_HTTPLIB=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_HTTPLIB=0)
endif()

if(ALSA_FOUND)
  target_include_directories(cratebridge_core PRIVATE ${ALSA_INCLUDE_DIRS})
  target_link_libraries(cratebridge_core PUBLIC ${ALSA_LIBRARIES})
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_ALSA=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_ALSA=0)
endif()

if(LIBDRM_FOUND)
  target_include_directories(cratebridge_core PRIVATE ${LIBDRM_INCLUDE_DIRS})
  target_link_libraries(cratebridge_core PUBLIC ${LIBDRM_LIBRARIES})
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBDRM=1)
else()
  target_compile_definitions(cratebridge_core PUBLIC CRATEBRIDGE_HAVE_LIBDRM=0)
endif()

if(WIN32)
  target_link_libraries(cratebridge_core PUBLIC ws2_32)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(cratebridge_core PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
  target_compile_options(cratebridge_core PRIVATE -Wall -Wextra -Wpedantic -Wno-unused-parameter)
endif()

if(CRATEBRIDGE_BUILD_HEADLESS_APP)
  add_executable(cratebridge src/main.cpp)
  target_link_libraries(cratebridge PRIVATE cratebridge_core)
endif()

# Option B scaffold: Linux-only virtual-folder staging daemon + LD_PRELOAD library.
# No Option A UI overlay, no kernel CIFS, no libfuse3 required.
if(UNIX AND NOT APPLE)
  add_executable(cratebridge-daemon src/vfs/daemon_main.cpp)
  target_link_libraries(cratebridge-daemon PRIVATE cratebridge_core)

  add_library(cratebridge_vfs SHARED
    src/vfs/preload_vfs.cpp
    src/vfs/vfs_protocol.cpp
    src/core/error.cpp
    src/core/path_safety.cpp
  )
  target_include_directories(cratebridge_vfs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(cratebridge_vfs PRIVATE nlohmann_json::nlohmann_json)
  endif()
  target_link_libraries(cratebridge_vfs PRIVATE dl)
  set_target_properties(cratebridge_vfs PROPERTIES
    OUTPUT_NAME "cratebridge_vfs"
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
  )
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cratebridge_vfs PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
  endif()

  # Pure-C, zero-dependency cold-boot restorer (cb_restore.so).
  add_library(cb_restore SHARED
    packaging/launcher/Launchers/CrateBridge/startup-addin/device-restore/cb_restore.c
  )
  set_target_properties(cb_restore PROPERTIES
    PREFIX ""
    OUTPUT_NAME "cb_restore"
    C_VISIBILITY_PRESET hidden
  )
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cb_restore PRIVATE -Wall -Wextra -fvisibility=hidden)
  endif()

  # Pure-C, zero-dependency display/input/RawMIDI overlay shim (libcratebridge_dispswap.so).
  add_library(cratebridge_dispswap SHARED
    packaging/launcher/Launchers/CrateBridge/startup-addin/dispswap/cb_dispswap.c
  )
  target_include_directories(cratebridge_dispswap PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  target_link_libraries(cratebridge_dispswap PRIVATE dl Threads::Threads)
  set_target_properties(cratebridge_dispswap PROPERTIES
    OUTPUT_NAME "cratebridge_dispswap"
    C_VISIBILITY_PRESET hidden
  )
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cratebridge_dispswap PRIVATE -Wall -Wextra -fvisibility=hidden)
  endif()

  # Pure-C, zero-dependency ALSA playback mixer shim (libcratebridge_audio.so).
  add_library(cratebridge_audio SHARED
    packaging/launcher/Launchers/CrateBridge/startup-addin/audio/cb_audio.c
  )
  target_include_directories(cratebridge_audio PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
  )
  target_link_libraries(cratebridge_audio PRIVATE dl Threads::Threads)
  set_target_properties(cratebridge_audio PROPERTIES
    OUTPUT_NAME "cratebridge_audio"
    C_VISIBILITY_PRESET hidden
  )
  if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cratebridge_audio PRIVATE -Wall -Wextra -fvisibility=hidden)
  endif()
endif()

# Separate GPL-2.0 AFP helper process (NEVER linked into GPL-3.0 cratebridge)
if(CRATEBRIDGE_ENABLE_AFP_HELPER)
  add_subdirectory(src/afp/helper)
endif()

if(CRATEBRIDGE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
