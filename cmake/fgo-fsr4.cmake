# The FSR 4 module for Linux (modules/fsr4, MIT): a shared library of its own that the renderer loads at run time
# (vk_upscale_ffx.cpp). It needs the headers of AMD's FSR SDK (FGO_FFX_ROOT) and Vulkan headers that know
# VK_EXT_shader_float8 and VK_KHR_compute_shader_derivatives (FGO_FSR4_VULKAN_HEADERS, 1.4.354).
# fgo_add_fsr4(<renderer target>) also builds the module whenever the renderer is built.
function(fgo_add_fsr4 target)
  set(FGO_FSR4_VULKAN_HEADERS "${CMAKE_SOURCE_DIR}/build/deps/vulkan-headers-1.4.354/Vulkan-Headers-1.4.354/include" CACHE PATH "Vulkan headers of the FSR 4 module")
  set(sdk "${FGO_FFX_ROOT}/Kits/FidelityFX")
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64" OR NOT EXISTS "${sdk}/upscalers/include/ffx_upscale.h" OR NOT EXISTS "${FGO_FSR4_VULKAN_HEADERS}/vulkan/vulkan.h")
    message(STATUS "FSR 4: no FSR SDK headers or no Vulkan 1.4 headers; no FSR 4 module")
    return()
  endif()
  add_library(chaldea_fsr4 MODULE "${CMAKE_SOURCE_DIR}/modules/fsr4/fsr4up.cpp" "${CMAKE_SOURCE_DIR}/modules/fsr4/chaldea_fsr4.cpp")
  set_target_properties(chaldea_fsr4 PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  target_include_directories(chaldea_fsr4 BEFORE PRIVATE "${FGO_FSR4_VULKAN_HEADERS}" "${sdk}")
  # its constants are computed on the CPU as AMD's are: no fused multiply-adds
  target_compile_options(chaldea_fsr4 PRIVATE -w -ffp-contract=off)
  target_link_options(chaldea_fsr4 PRIVATE -Wl,-z,defs -Wl,-z,noexecstack)
  target_link_libraries(chaldea_fsr4 PRIVATE ${CMAKE_DL_LIBS} m)
  add_dependencies(${target} chaldea_fsr4)
  message(STATUS "FSR 4: module for Linux")
endfunction()
