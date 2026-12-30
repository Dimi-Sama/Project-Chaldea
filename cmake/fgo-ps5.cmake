# The program for a PlayStation 5: archives only (cmake/ps5-prospero.cmake), which scripts/ps5/kit.sh links with the graphics driver.
# The C++ side is that of Linux, with the memory, signal and controller code of the older console (FGO_PS4: both descend from FreeBSD).
enable_language(CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(FGO_GLSLANG_ROOT "" CACHE PATH "glslang install prefix for the console")
set(FGO_PS5_COMMIT "unknown" CACHE STRING "Shown in the log")
if(NOT EXISTS "${FGO_VULKAN_HEADERS}/vulkan/vulkan.h" OR NOT EXISTS "${FGO_GLSLANG_ROOT}/lib/libglslang.a")
  message(FATAL_ERROR "FGO_VULKAN_HEADERS and FGO_GLSLANG_ROOT are required")
endif()
set(FGO_CARGO "elsewhere") # scripts/ps5/build.sh makes the Rust library
include(cmake/fgo-rust.cmake)
add_library(fgo_runtime_rs INTERFACE)
add_compile_definitions(FGO_PS4=1 FGO_PS5=1)
# Threads, and what a title is refused or has otherwise: src/platform/ps5/ps5_system.c.
foreach(name pthread_create=fgo_ps5_thread_create pthread_join=fgo_ps5_thread_join pthread_detach=fgo_ps5_thread_detach realpath=fgo_ps5_realpath lstat=fgo_ps5_lstat
        dlopen=fgo_ps5_dlopen dlsym=fgo_ps5_dlsym dlclose=fgo_ps5_dlclose dlerror=fgo_ps5_dlerror)
  add_compile_options($<$<NOT:$<BOOL:$<TARGET_PROPERTY:FGO_PS5_OWN_NAMES>>>:-D${name}>)
endforeach()
add_library(fgo_core INTERFACE)
target_include_directories(fgo_core INTERFACE src/core)
fgo_add_vk_glsl()
target_include_directories(fgo_vk_glsl PRIVATE "${FGO_GLSLANG_ROOT}/include")
add_library(fgo_semantics STATIC src/core/backends.c src/render/renderer_globals.c src/render/vulkan/vk_backend.cpp src/render/vulkan/vk_gl.cpp
  ${FGO_VK_PRESENT_SOURCES} src/render/vulkan/vk_window_ps5.cpp src/render/vulkan/vk_upscale_fsr2.cpp src/render/vulkan/vk_upscale_dlss.cpp
  src/render/vulkan/vk_upscale_ffx.cpp)
target_include_directories(fgo_semantics PUBLIC src/core PRIVATE experiments/renderer-002 src/render/vulkan experiments/renderer-001 "${FGO_VULKAN_HEADERS}")
target_compile_definitions(fgo_semantics PRIVATE FGO_HAS_VK3=1)
target_link_libraries(fgo_semantics PUBLIC fgo_core PRIVATE fgo_vk_glsl)
include(cmake/fgo-fsr2.cmake)
fgo_add_fsr2(fgo_semantics "${FGO_VULKAN_HEADERS}")
include(cmake/fgo-ffx.cmake)
fgo_add_ffx(fgo_semantics)
if(EXISTS "${FGO_FSR1_ROOT}/ffx_fsr1.h")
  set_source_files_properties(src/render/vulkan/vk_scale.cpp src/render/vulkan/vk_present_rust.cpp PROPERTIES INCLUDE_DIRECTORIES "${FGO_FSR1_ROOT}"
    COMPILE_DEFINITIONS "FGO_HAS_FSR1;FGO_FSR1_DIR=\"/app0/share/fsr1\"")
endif()

add_library(fgo_runtime STATIC src/runtime/rust_library.c src/platform/ps4/gamepad_ps4.c src/platform/ps4/ps4_memory.c)
target_include_directories(fgo_runtime PUBLIC src/runtime src/guest/boot src/runtime/overlay src/runtime/frontend src/platform/ps4)
target_compile_definitions(fgo_runtime PUBLIC FGO_HAVE_PS4_PAD=1)
target_link_libraries(fgo_runtime PUBLIC fgo_semantics)
fgo_add_portable_bootstrap()
fgo_add_drawing_lists()
add_library(fgo_guest_host STATIC src/guest/host_image_posix.c)
target_include_directories(fgo_guest_host PUBLIC src/guest)
target_link_libraries(fgo_guest_host PUBLIC fgo_runtime)
target_compile_definitions(fgo_guest_host PRIVATE FGO_OWNED_CHECKOUT="/app0")
fgo_add_guest_threads()

add_library(fgo_whole_boot STATIC src/guest/boot/executor/whole_boot.cpp ${FGO_GUEST_EH_SOURCES} src/guest/boot/executor/win32_posix.cpp
  ${FGO_GUEST_CRT_SOURCES} ${FGO_STARTUP_C_SOURCE} src/guest/boot/indexed_probe_win32.cpp)
target_include_directories(fgo_whole_boot PUBLIC src/guest/boot PRIVATE src/guest src/guest/boot/executor)
target_compile_definitions(fgo_whole_boot PRIVATE FGO_RUST_GUEST=1 FGO_GAME_MODULE=1 FGO_HAVE_PROMOTED=1)
target_compile_options(fgo_whole_boot PRIVATE -O1 -ffp-contract=off -fno-strict-aliasing $<$<COMPILE_LANGUAGE:CXX>:-mxsave>)
target_link_libraries(fgo_whole_boot PUBLIC fgo_runtime fgo_portable_bootstrap PRIVATE fgo_guest_host fgo_boot_thread_primitives
  fgo_boot_atomic_memory fgo_boot_worker_host fgo_indexed_diagnostic fgo_indexed_snapshot)
include(cmake/fgo-native-sources.cmake)
target_sources(fgo_whole_boot PRIVATE ${fgo_native_sources})

add_library(fgo_program STATIC src/guest/boot/executor/session.c src/platform/ps5/ps5_main.c)
target_link_libraries(fgo_program PRIVATE fgo_whole_boot)
set_property(SOURCE src/guest/boot/executor/session.c APPEND PROPERTY COMPILE_DEFINITIONS main=fgo_program_main)
target_compile_definitions(fgo_program PRIVATE FGO_PS5_COMMIT="${FGO_PS5_COMMIT}")
add_library(fgo_system STATIC src/platform/ps5/ps5_system.c)
set_target_properties(fgo_system PROPERTIES FGO_PS5_OWN_NAMES ON)
