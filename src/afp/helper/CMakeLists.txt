# Separate GPL-2.0 AFP helper process (Netatalk/netatalk-client, libafpsl).
# NEVER linked into or copied into the GPL-3.0 `cratebridge` binary.
#
# Note: Netatalk/netatalk-client (commit 4fbd66b4bd8424ff52e1928f5297e9d9ae3c6e35)
# uses Meson (>=0.62) and POSIX headers (sys/statvfs.h, syslog.h, utime.h, libgcrypt).
# On hosts where libafpsl is already built/installed via Meson/pkg-config, this
# builds the real `cratebridge-afp-helper` binary. Otherwise it reports clearly.

cmake_minimum_required(VERSION 3.16)
project(cratebridge-afp-helper LANGUAGES CXX)

if(UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(AFPSL QUIET libafpsl)
  endif()
  if(AFPSL_FOUND)
    if(NOT TARGET nlohmann_json::nlohmann_json)
      find_package(nlohmann_json REQUIRED)
    endif()
    add_executable(cratebridge-afp-helper main.cpp)
    target_compile_features(cratebridge-afp-helper PRIVATE cxx_std_17)
    target_include_directories(cratebridge-afp-helper PRIVATE ${AFPSL_INCLUDE_DIRS})
    target_link_directories(cratebridge-afp-helper PRIVATE ${AFPSL_LIBRARY_DIRS})
    target_link_libraries(cratebridge-afp-helper PRIVATE ${AFPSL_LIBRARIES} nlohmann_json::nlohmann_json)
    target_compile_definitions(cratebridge-afp-helper PRIVATE CRATEBRIDGE_HAVE_LIBAFPSL=1)
  else()
    message(STATUS "AFP helper: libafpsl (Netatalk/netatalk-client, Meson GPL-2.0) not found on this host; skipping binary link (no silent library switch).")
  endif()
else()
  message(STATUS "AFP helper: skipped on non-Linux host (Netatalk/netatalk-client requires POSIX + Meson + libafpsl; no silent library switch).")
endif()
