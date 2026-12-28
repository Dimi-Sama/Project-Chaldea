# NVIDIA DLSS SDK (official release github.com/NVIDIA/DLSS 310.9.16, NVIDIA RTX SDKs license; never committed) linked
# into the renderer from FGO_DLSS_ROOT, laid out as the release's include/ and lib/<platform>/ trees:
#   Windows x86-64: lib/Windows_x86_64/x64/nvsdk_ngx_d.lib (dynamic CRT, the project's /MD)
#   Linux x86-64:   lib/Linux_x86_64/libnvsdk_ngx.a
# The DLSS runtime (lib/<platform>/rel/nvngx_dlss.dll | libnvidia-ngx-dlss.so.<version>) is loaded at run time by NGX from
# the executable's folder or FGO_DLSS_RUNTIME_DIR. Without the SDK the renderer reports DLSS unavailable.
# fgo_add_dlss(<renderer target>) links it and defines FGO_HAS_DLSS for vk_upscale_dlss.cpp.
function(fgo_add_dlss target)
  set(FGO_DLSS_ROOT "${CMAKE_SOURCE_DIR}/build/deps/nvidia-dlss-310.9.16" CACHE PATH "NVIDIA DLSS SDK release")
  if(WIN32)
    set(lib "${FGO_DLSS_ROOT}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(lib "${FGO_DLSS_ROOT}/lib/Linux_x86_64/libnvsdk_ngx.a")
  else()
    message(STATUS "DLSS: no NGX library for ${CMAKE_SYSTEM_PROCESSOR}; the renderer is built without it")
    return()
  endif()
  if(NOT EXISTS "${FGO_DLSS_ROOT}/include/nvsdk_ngx_vk.h" OR NOT EXISTS "${lib}")
    message(STATUS "DLSS: not found in ${FGO_DLSS_ROOT}; the renderer is built without it")
    return()
  endif()
  set(src "${CMAKE_SOURCE_DIR}/src/render/vulkan/vk_upscale_dlss.cpp")
  set_property(SOURCE "${src}" APPEND PROPERTY COMPILE_DEFINITIONS FGO_HAS_DLSS)
  # upscale_built() (vk_upscale_fsr2.cpp) answers for every backend: without the define there DLSS was never reported as
  # built, and the menu could not offer it by itself (V0.3.1 to V0.3.2: only an explicit FGO_VK_UPSCALER=dlss reached it)
  set_property(SOURCE "${CMAKE_SOURCE_DIR}/src/render/vulkan/vk_upscale_fsr2.cpp" APPEND PROPERTY COMPILE_DEFINITIONS FGO_HAS_DLSS)
  set_property(SOURCE "${src}" APPEND PROPERTY INCLUDE_DIRECTORIES "${FGO_DLSS_ROOT}/include")
  target_link_libraries(${target} PRIVATE "${lib}")
  if(NOT WIN32)
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
  endif()
  message(STATUS "DLSS: NVIDIA DLSS SDK from ${FGO_DLSS_ROOT}")
endfunction()
