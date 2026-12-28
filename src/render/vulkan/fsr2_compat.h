/* Forced include of the AMD FidelityFX FSR 2.2.1 sources (compiled into this project from the official release, MIT,
 * never committed; cmake/fgo-fsr2.cmake). The renderer loads Vulkan at run time (VK_NO_PROTOTYPES), and the SDK's Vulkan
 * backend calls a few instance-level entry points by name: they are mapped to pointers that vk_upscale_fsr2.cpp fills
 * from the device's own table before the SDK is used. Non-Windows builds also get the two MSVC helpers the sources use. */
#ifndef FGO_FSR2_COMPAT_H
#define FGO_FSR2_COMPAT_H
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#ifdef __cplusplus
extern "C" {
#endif
extern PFN_vkGetPhysicalDeviceProperties fgo_ffx_vkGetPhysicalDeviceProperties;
extern PFN_vkGetPhysicalDeviceProperties2 fgo_ffx_vkGetPhysicalDeviceProperties2;
extern PFN_vkGetPhysicalDeviceFeatures2 fgo_ffx_vkGetPhysicalDeviceFeatures2;
extern PFN_vkGetPhysicalDeviceMemoryProperties fgo_ffx_vkGetPhysicalDeviceMemoryProperties;
extern PFN_vkEnumerateDeviceExtensionProperties fgo_ffx_vkEnumerateDeviceExtensionProperties;
extern PFN_vkGetDeviceProcAddr fgo_ffx_vkGetDeviceProcAddr;
#ifdef __cplusplus
}
#endif
#define vkGetPhysicalDeviceProperties fgo_ffx_vkGetPhysicalDeviceProperties
#define vkGetPhysicalDeviceProperties2 fgo_ffx_vkGetPhysicalDeviceProperties2
#define vkGetPhysicalDeviceFeatures2 fgo_ffx_vkGetPhysicalDeviceFeatures2
#define vkGetPhysicalDeviceMemoryProperties fgo_ffx_vkGetPhysicalDeviceMemoryProperties
#define vkEnumerateDeviceExtensionProperties fgo_ffx_vkEnumerateDeviceExtensionProperties
#define vkGetDeviceProcAddr fgo_ffx_vkGetDeviceProcAddr
#if !defined(_WIN32) && defined(__cplusplus)
#include <wchar.h>
#include <stddef.h>
#include <locale> /* std::wstring_convert, which the SDK's Vulkan backend reaches through <codecvt> on MSVC only */
#ifndef _countof
#define _countof(a) (sizeof(a)/sizeof((a)[0]))
#endif
template<size_t N> inline int wcscpy_s(wchar_t (&dst)[N],const wchar_t *src){wcsncpy(dst,src,N-1);dst[N-1]=0;return 0;}
#endif
#endif
