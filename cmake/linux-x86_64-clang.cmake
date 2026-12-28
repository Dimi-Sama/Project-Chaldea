# Cross-compilation to Linux x86-64 (glibc) with the installed LLVM: clang / clang++ and lld, against the pinned sysroot
# of scripts/linux/fetch-sysroot.sh. On a Linux machine the same project builds natively with clang (no toolchain file).
#
#   cmake -S . -B build/linux -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/linux-x86_64-clang.cmake [-DFGO_LLVM_BIN=...]
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
if(NOT FGO_LLVM_BIN)
  set(FGO_LLVM_BIN "C:/Program Files/LLVM/bin")
endif()
if(NOT FGO_LINUX_SYSROOT)
  get_filename_component(FGO_LINUX_SYSROOT "${CMAKE_CURRENT_LIST_DIR}/../build/deps/linux-sysroot-bullseye-amd64" ABSOLUTE)
endif()
if(NOT EXISTS "${FGO_LINUX_SYSROOT}/fgo-pin.json")
  message(FATAL_ERROR "No pinned Linux sysroot at ${FGO_LINUX_SYSROOT}: run sh scripts/linux/fetch-sysroot.sh")
endif()
set(FGO_LLVM_BIN "${FGO_LLVM_BIN}" CACHE PATH "LLVM bin directory (clang, clang++, ld.lld, llvm-ar)")
set(FGO_LINUX_SYSROOT "${FGO_LINUX_SYSROOT}" CACHE PATH "Linux x86-64 sysroot")
# try_compile projects re-read this file: hand the two locations on to them
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES FGO_LLVM_BIN FGO_LINUX_SYSROOT)
if(CMAKE_HOST_WIN32)
  set(fgo_exe ".exe")
endif()
set(CMAKE_C_COMPILER "${FGO_LLVM_BIN}/clang${fgo_exe}")
set(CMAKE_CXX_COMPILER "${FGO_LLVM_BIN}/clang++${fgo_exe}")
set(CMAKE_AR "${FGO_LLVM_BIN}/llvm-ar${fgo_exe}" CACHE FILEPATH "")
set(CMAKE_RANLIB "${FGO_LLVM_BIN}/llvm-ranlib${fgo_exe}" CACHE FILEPATH "")
set(CMAKE_C_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_SYSROOT "${FGO_LINUX_SYSROOT}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_FIND_ROOT_PATH "${FGO_LINUX_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
# pkg-config of the cross build: scripts/linux/pkg-config.py (reads the sysroot's .pc files), passed as
# -DPKG_CONFIG_EXECUTABLE=<python> -DPKG_CONFIG_ARGN=<path of the script>
