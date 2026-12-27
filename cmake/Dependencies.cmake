include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# Pinned upstream commits verified on 26 Dec 2026:
# - sahlberg/libsmb2:               f48ceca3184ad718a9db20d98266678adc9dcd80 (LGPL-2.1)
# - Netatalk/netatalk-client:       4fbd66b4bd8424ff52e1928f5297e9d9ae3c6e35 (GPL-2.0, separate helper ONLY)
# - robinlinden/libsodium-cmake:    9b2848dfc1b917a9410f0de9d81059b26cbfaa8d (builds jedisct1/libsodium, ISC)
# - lvgl/lvgl:                      2d4f6d437706e2033b07379863cac0b8e07068af (MIT)
# - breakfastquay/rubberband:       4b373f4502b64ce33aaceb7a6b1fe6283e070715 (GPL-2.0-or-later, verified 26 Dec 2026)
# - Signalsmith-Audio/signalsmith-stretch: 88061fd4eda56a2353c5d65c74aa3f4ccf76f9da (MIT)
# - Signalsmith-Audio/linear:       7bb1c8f36794d6980080ce817c91f8da8fe56a66 (MIT)
# - mackron/dr_libs:                dfbebc36e7a17a0f9511798c1bd77d96f0e74413 (Public Domain / MIT-0)
# - nothings/stb:                   21866938dc8288aec83f31bb02e655a0d3847cd7 (Public Domain / MIT)
# - nlohmann/json:                  f19ae72ba9be6d51f0c360915228bfd52077f114 (MIT)
# - yhirose/cpp-httplib:            73880a51b32a3312fb2e4515072c6e310f376ded (MIT)

if(CRATEBRIDGE_ENABLE_SMB2)
  set(ENABLE_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(ENABLE_LIBKRB5 OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    libsmb2
    URL https://github.com/sahlberg/libsmb2/archive/f48ceca3184ad718a9db20d98266678adc9dcd80.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(libsmb2)
endif()

if(CRATEBRIDGE_ENABLE_SODIUM)
  set(SODIUM_DISABLE_TESTS ON CACHE BOOL "" FORCE)
  set(SODIUM_STATIC ON CACHE BOOL "" FORCE)
  FetchContent_Declare(
    libsodium_cmake
    URL https://github.com/robinlinden/libsodium-cmake/archive/9b2848dfc1b917a9410f0de9d81059b26cbfaa8d.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(libsodium_cmake)
endif()

FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/archive/f19ae72ba9be6d51f0c360915228bfd52077f114.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(JSON_BuildTests OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(nlohmann_json)

if(CRATEBRIDGE_ENABLE_WEB_COMPANION)
  FetchContent_Declare(
    cpp_httplib
    URL https://github.com/yhirose/cpp-httplib/archive/73880a51b32a3312fb2e4515072c6e310f376ded.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_GetProperties(cpp_httplib)
  if(NOT cpp_httplib_POPULATED)
    FetchContent_Populate(cpp_httplib)
  endif()
  set(CRATEBRIDGE_HTTPLIB_DIR ${cpp_httplib_SOURCE_DIR})
endif()

FetchContent_Declare(
  dr_libs
  URL https://github.com/mackron/dr_libs/archive/dfbebc36e7a17a0f9511798c1bd77d96f0e74413.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_GetProperties(dr_libs)
if(NOT dr_libs_POPULATED)
  FetchContent_Populate(dr_libs)
endif()
set(CRATEBRIDGE_DR_LIBS_DIR ${dr_libs_SOURCE_DIR})

FetchContent_Declare(
  stb
  URL https://github.com/nothings/stb/archive/21866938dc8288aec83f31bb02e655a0d3847cd7.tar.gz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_GetProperties(stb)
if(NOT stb_POPULATED)
  FetchContent_Populate(stb)
endif()
set(CRATEBRIDGE_STB_DIR ${stb_SOURCE_DIR})

if(CRATEBRIDGE_ENABLE_SIGNALSMITH)
  FetchContent_Declare(
    signalsmith_stretch
    URL https://github.com/Signalsmith-Audio/signalsmith-stretch/archive/88061fd4eda56a2353c5d65c74aa3f4ccf76f9da.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_GetProperties(signalsmith_stretch)
  if(NOT signalsmith_stretch_POPULATED)
    FetchContent_Populate(signalsmith_stretch)
  endif()
  set(CRATEBRIDGE_SIGNALSMITH_INCLUDE_DIR ${signalsmith_stretch_SOURCE_DIR})

  FetchContent_Declare(
    signalsmith_linear
    URL https://github.com/Signalsmith-Audio/linear/archive/7bb1c8f36794d6980080ce817c91f8da8fe56a66.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_GetProperties(signalsmith_linear)
  if(NOT signalsmith_linear_POPULATED)
    FetchContent_Populate(signalsmith_linear)
  endif()
  set(CRATEBRIDGE_SIGNALSMITH_LINEAR_INCLUDE_DIR ${signalsmith_linear_SOURCE_DIR}/include)
endif()

if(CRATEBRIDGE_ENABLE_RUBBERBAND)
  FetchContent_Declare(
    rubberband
    URL https://github.com/breakfastquay/rubberband/archive/4b373f4502b64ce33aaceb7a6b1fe6283e070715.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_GetProperties(rubberband)
  if(NOT rubberband_POPULATED)
    FetchContent_Populate(rubberband)
  endif()
  add_library(cratebridge_rubberband STATIC
    ${rubberband_SOURCE_DIR}/single/RubberBandSingle.cpp
  )
  target_include_directories(cratebridge_rubberband PUBLIC
    ${rubberband_SOURCE_DIR}
  )
  target_compile_definitions(cratebridge_rubberband PRIVATE
    PROCESS_SAMPLE_TYPE=float
  )
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(cratebridge_rubberband PRIVATE -w)
  endif()
endif()

if(CRATEBRIDGE_ENABLE_LVGL)
  set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
  set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
  set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/lv_conf.h" CACHE PATH "" FORCE)
  set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/src/ui/lv_conf.h" CACHE PATH "" FORCE)
  FetchContent_Declare(
    lvgl
    URL https://github.com/lvgl/lvgl/archive/2d4f6d437706e2033b07379863cac0b8e07068af.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  )
  FetchContent_MakeAvailable(lvgl)
endif()
