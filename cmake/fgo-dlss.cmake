# The DLSS module (modules/dlss, MIT): a shared library of its own, the only program that is linked with NVIDIA's code. The
# renderer loads it at run time (vk_upscale_dlss.cpp) and is itself built without the SDK.
# It needs the NVIDIA DLSS SDK (official release github.com/NVIDIA/DLSS 310.9.16, NVIDIA RTX SDKs license; never committed)
# in FGO_DLSS_ROOT, laid out as the release's include/ and lib/<platform>/ trees:
#   Windows x86-64: lib/Windows_x86_64/x64/nvsdk_ngx_d.lib (dynamic CRT, the project's /MD)
#   Linux x86-64:   lib/Linux_x86_64/libnvsdk_ngx.a
# Without the SDK no module is built and the renderer reports DLSS unavailable.
# fgo_add_dlss(<renderer target> <Vulkan headers>) also builds the module whenever the renderer is built.
function(fgo_add_dlss target vulkan_headers)
  set(FGO_DLSS_ROOT "${CMAKE_SOURCE_DIR}/build/deps/nvidia-dlss-310.9.16" CACHE PATH "NVIDIA DLSS SDK release")
  if(NOT WIN32)
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
  endif()
  if(WIN32)
    set(lib "${FGO_DLSS_ROOT}/lib/Windows_x86_64/x64/nvsdk_ngx_d.lib")
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(lib "${FGO_DLSS_ROOT}/lib/Linux_x86_64/libnvsdk_ngx.a")
  else()
    message(STATUS "DLSS: no NGX library for ${CMAKE_SYSTEM_PROCESSOR}; no DLSS module")
    return()
  endif()
  if(NOT EXISTS "${FGO_DLSS_ROOT}/include/nvsdk_ngx_vk.h" OR NOT EXISTS "${lib}")
    message(STATUS "DLSS: SDK not found in ${FGO_DLSS_ROOT}; no DLSS module")
    return()
  endif()
  add_library(chaldea_dlss MODULE "${CMAKE_SOURCE_DIR}/modules/dlss/chaldea_dlss.cpp")
  set_target_properties(chaldea_dlss PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  target_include_directories(chaldea_dlss PRIVATE "${FGO_DLSS_ROOT}/include" "${vulkan_headers}")
  target_compile_definitions(chaldea_dlss PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(chaldea_dlss PRIVATE "${lib}")
  if(WIN32)
    target_compile_options(chaldea_dlss PRIVATE /EHsc)
  else()
    # only the one entry is visible
    target_link_options(chaldea_dlss PRIVATE -Wl,--exclude-libs,ALL -Wl,-z,noexecstack)
    target_link_libraries(chaldea_dlss PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
  endif()
  add_dependencies(${target} chaldea_dlss)
  message(STATUS "DLSS: module with the NVIDIA DLSS SDK from ${FGO_DLSS_ROOT}")
endfunction()
