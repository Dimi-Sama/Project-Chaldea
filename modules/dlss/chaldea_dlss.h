/* SPDX-License-Identifier: MIT
 * The plain C interface of the DLSS module (chaldea_dlss.dll / libchaldea_dlss.so).
 *
 * The module is the only program of this project that contains NVIDIA code (the NGX library of the DLSS SDK). It is a
 * file of its own, under the MIT licence, that a Vulkan renderer may load at run time; without it, or without NVIDIA's
 * DLSS runtime, the renderer works and only lacks DLSS. Nothing here is specific to one game or renderer.
 *
 * Threads: every call comes from the thread that records the command buffers. Strings are UTF-8. */
#ifndef CHALDEA_DLSS_H
#define CHALDEA_DLSS_H
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>
#ifdef __cplusplus
extern "C" {
#endif

#define CHALDEA_DLSS_ABI 1u
#define CHALDEA_DLSS_ENTRY "chaldea_dlss_get"

typedef struct chaldea_dlss chaldea_dlss;

enum { /* chaldea_dlss_open_info::quality */
    CHALDEA_DLSS_QUALITY=0,CHALDEA_DLSS_NATIVE=1 /* DLAA */,CHALDEA_DLSS_BALANCED=2,CHALDEA_DLSS_PERFORMANCE=3,CHALDEA_DLSS_ULTRA_PERFORMANCE=4
};

typedef struct chaldea_dlss_open_info {
    VkInstance instance; VkPhysicalDevice physical; VkDevice device;
    PFN_vkGetInstanceProcAddr get_instance_proc; PFN_vkGetDeviceProcAddr get_device_proc;
    const char *project_id;             /* a GUID of the application's own */
    const char *engine_version;
    const char *log_dir;                /* a folder NGX may write to */
    const char *const *runtime_dirs;    /* where NVIDIA's DLSS runtime may be, first match wins */
    uint32_t runtime_dir_count;
    uint32_t output_width,output_height;
    uint32_t quality;
} chaldea_dlss_open_info;

typedef struct chaldea_dlss_sizes {
    uint32_t width,height;              /* the 3D size DLSS recommends for the output and the quality */
    uint32_t min_width,min_height,max_width,max_height;
    uint32_t native_offered;            /* DLAA exists at this output size */
} chaldea_dlss_sizes;

typedef struct chaldea_dlss_feature_info {
    uint32_t render_width,render_height,output_width,output_height;
    uint32_t depth_inverted,hdr;
} chaldea_dlss_feature_info;

typedef struct chaldea_dlss_image {
    VkImage image; VkImageView view; VkFormat format; uint32_t width,height;
} chaldea_dlss_image;

typedef struct chaldea_dlss_frame {
    chaldea_dlss_image color,depth,motion;   /* SHADER_READ_ONLY_OPTIMAL */
    chaldea_dlss_image output;               /* GENERAL, storage */
    uint32_t render_width,render_height;     /* the part of the inputs that was drawn, from the origin */
    float jitter_x,jitter_y;                 /* render pixels */
    float motion_scale_x,motion_scale_y;     /* to render pixels, previous minus current */
    float frame_ms;
    uint32_t reset;
} chaldea_dlss_frame;

/* Functions that can fail return 1 when they worked, else 0 with a reason in why (always terminated). */
typedef struct chaldea_dlss_api {
    uint32_t abi,size;
    /* the Vulkan extensions NGX wants; device = 0: of the instance, 1: of the device. Before anything is opened. */
    int (*extensions)(int device,const char *const **names,uint32_t *count);
    chaldea_dlss *(*open)(const chaldea_dlss_open_info *info,chaldea_dlss_sizes *sizes,char *why,size_t why_size);
    /* records the creation into cmd; once for one opened object */
    int (*create)(chaldea_dlss *,VkCommandBuffer cmd,const chaldea_dlss_feature_info *,char *why,size_t why_size);
    int (*evaluate)(chaldea_dlss *,VkCommandBuffer cmd,const chaldea_dlss_frame *,char *why,size_t why_size);
    void (*close)(chaldea_dlss *);           /* the device is idle */
} chaldea_dlss_api;

/* The one exported function; null when the module does not speak this version. */
typedef const chaldea_dlss_api *(*chaldea_dlss_get_fn)(uint32_t abi);

#ifdef __cplusplus
}
#endif
#endif
