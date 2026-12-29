# AMD FSR SDK 2.4.0 (official GPUOpen-LibrariesAndSDKs/FidelityFX-SDK v2.4.0; never committed): the FSR API headers from
# FGO_FFX_ROOT (Kits/FidelityFX/api/include, Kits/FidelityFX/upscalers/include). Its upscalers (FSR Upscaling 4.1.2,
# FSR 3.1.6) exist only as AMD's signed Windows DLLs (Kits/FidelityFX/signedbin/amd_fidelityfx_loader_vk.dll and
# amd_fidelityfx_upscaler_vk.dll), loaded at run time from the executable's folder or FGO_FFX_RUNTIME_DIR: nothing is linked.
# On Linux the same headers serve a library with the same API that the player has built (vk_upscale_ffx.cpp: fsr4up-vk).
function(fgo_add_ffx target)
  set(FGO_FFX_ROOT "${CMAKE_SOURCE_DIR}/build/deps/fidelityfx-sdk-2.4.0" CACHE PATH "AMD FSR SDK release (headers; signed DLLs at run time)")
  set(inc "${FGO_FFX_ROOT}/Kits/FidelityFX")
  if(NOT EXISTS "${inc}/api/include/ffx_api.h" OR NOT EXISTS "${inc}/upscalers/include/ffx_upscale.h")
    message(STATUS "FSR SDK: not found in ${FGO_FFX_ROOT}; the renderer is built without it")
    return()
  endif()
  foreach(src vk_upscale_ffx.cpp vk_upscale_fsr2.cpp)
    set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/render/vulkan/${src}" APPEND PROPERTY COMPILE_DEFINITIONS FGO_HAS_FFXAPI)
  endforeach()
  set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/render/vulkan/vk_upscale_ffx.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES "${inc}/api/include" "${inc}/upscalers/include")
  message(STATUS "FSR SDK: AMD FSR SDK 2.4.0 headers from ${FGO_FFX_ROOT}")
  if(NOT WIN32)
    return()
  endif()
  # standalone capability probe (no game code): which upscaler versions the SDK offers and creates on a device
  add_executable(ffx-sdk-probe "${CMAKE_SOURCE_DIR}/experiments/ffx-probe/ffx_sdk_probe.cpp")
  target_include_directories(ffx-sdk-probe PRIVATE "${inc}/api/include" "${inc}/upscalers/include" "${FGO_VULKAN_HEADERS}")
  target_compile_definitions(ffx-sdk-probe PRIVATE VK_NO_PROTOTYPES NOMINMAX)
endfunction()
