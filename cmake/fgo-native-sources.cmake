# Native engine reconstruction (src/native): sources linked into the runner on every platform graph
# (CMakeLists.txt for Windows, cmake/fgo-linux.cmake for Linux and Android, cmake/fgo-ps4.cmake for PS4).
set(fgo_native_core_sources
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/core/native_registry.cpp)
set(fgo_native_compat_sources
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/compat/image_page_census.cpp)
set(fgo_native_system_sources
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/economy/gp_manager.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/economy/standalone_session.cpp)
# The particle builder and the grid sample are hot arithmetic code: optimised like the translated pool it replaces (the target builds -O1).
if(MSVC)
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/native/effects/particle_builder.cpp PROPERTIES COMPILE_OPTIONS "/clang:-O2")
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/native/render/grid_sample.cpp PROPERTIES COMPILE_OPTIONS "/clang:-O2")
else()
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/native/effects/particle_builder.cpp PROPERTIES COMPILE_OPTIONS "-O2")
  set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/src/native/render/grid_sample.cpp PROPERTIES COMPILE_OPTIONS "-O2")
endif()
set(fgo_native_sources
  ${fgo_native_core_sources}
  ${fgo_native_compat_sources}
  ${fgo_native_system_sources}
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/economy/gp_manager_guest.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/probe.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/diagnostics/load_watch.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/promoted.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/effects/particle_builder.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/render/grid_sample.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/src/native/subsystems.cpp)
# With cargo they are Rust (src/runtime-rs/src/native) and these files are what its comparison test runs against. Not taken over:
# the arcade economy (FGO_SESSION=arcade is the game's own code there), promoted.cpp, grid_sample.cpp and image_page_census.cpp.
set(FGO_NATIVE_CXX_SOURCES ${fgo_native_sources})
if(FGO_CARGO)
  set(fgo_native_sources)
endif()
