# Scaffold toolchain file for MPC Gen 2 (8-core ARM, aarch64-linux-gnu).
# STATUS: PLACEHOLDER — target MPC cross-compile sysroot and file32/file64 arch
# are NOT YET PINNED OR VERIFIED. Do not claim hardware-ready packaging until
# CRATEBRIDGE_MPC_SYSROOT points to a verified target sysroot.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(DEFINED ENV{CRATEBRIDGE_MPC_SYSROOT} AND NOT "$ENV{CRATEBRIDGE_MPC_SYSROOT}" STREQUAL "")
  set(CMAKE_SYSROOT "$ENV{CRATEBRIDGE_MPC_SYSROOT}")
endif()

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_AR aarch64-linux-gnu-ar)
set(CMAKE_STRIP aarch64-linux-gnu-strip)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
