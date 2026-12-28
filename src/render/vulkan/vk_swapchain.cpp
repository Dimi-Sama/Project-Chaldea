/* The window's pictures and the presentation of a frame. vk_present_rust.cpp has the same functions over the Rust ones. */
#include "vk_internal.h"
#include "vk_window.h"
#include "presentation.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}
#define CHECK(d,expr,op) do{VkResult r_=(expr);if(r_!=VK_SUCCESS)return vk_result(d,r_,op);}while(0)
static fgo_status wait_present_fence(Device *d,uint32_t index){
    if(!d->has_present_fences||!d->swap.pictures[index].pending)return FGO_OK;
    VkResult result=d->fn.WaitForFences(d->device,1,&d->swap.pictures[index].shown,VK_TRUE,UINT64_MAX);
    if(result!=VK_SUCCESS){d->present_fence_errors++;return vk_result(d,result,"present completion vkWaitForFences");}
    d->swap.pictures[index].pending=0;d->present_fence_completions++;return FGO_OK;
}
static fgo_status wait_presentations(Device *d){
    for(uint32_t i=0;i<d->swap.count;++i){fgo_status status=wait_present_fence(d,i);if(status)return status;}
    return d->present_fence_errors?FGO_DRIVER_ERROR:FGO_OK;
}
fgo_status vk_swapchain_destroy(Device *d,bool shutdown){
    vk_recorder_flush(d);
    VkResult idle=d->device?d->fn.DeviceWaitIdle(d->device):VK_SUCCESS;
    fgo_status status=idle==VK_SUCCESS?wait_presentations(d):vk_result(d,idle,"swapchain retirement vkDeviceWaitIdle");
    if(status&&!shutdown)return status;
    if(d->has_present_fences)logf(d,status?2:0,
        "Vulkan present completion: submitted=%llu completed=%llu pending=%zu waitErrors=%llu status=%u",
        (unsigned long long)d->present_fence_submissions,(unsigned long long)d->present_fence_completions,
        (size_t)std::count_if(d->swap.pictures,d->swap.pictures+d->swap.count,[](const Swapchain::Picture &p){return p.pending!=0;}),
        (unsigned long long)d->present_fence_errors,(unsigned)status);
    if(status)logf(d,3,"Vulkan presentation completion failed; existing device-error cleanup continues without a successful synchronization claim");
    /* Fences, when supported, prove that presentation has released the payload
       references. Unextended Vulkan has no equivalent shutdown completion
       primitive; keep its existing swapchain-before-semaphore fallback. */
    vk_overlay_swapchain_released(d); /* its views of the swapchain images */
    if(d->swapchain)d->fn.DestroySwapchainKHR(d->device,d->swapchain,nullptr);d->swapchain=VK_NULL_HANDLE;
    Swapchain &w=d->swap;
    for(auto &p:w.pictures)if(p.shown)d->fn.DestroyFence(d->device,p.shown,nullptr);
    for(auto &p:w.pictures)if(p.ready)d->fn.DestroySemaphore(d->device,p.ready,nullptr);
    for(auto &a:w.acquisitions)if(a.semaphore)d->fn.DestroySemaphore(d->device,a.semaphore,nullptr);
    for(auto &p:w.pictures)p=Swapchain::Picture();for(auto &a:w.acquisitions)a=Swapchain::Acquisition();
    w.count=0;w.next=0;return status;
}
fgo_status vk_swapchain_create(Device *d){
    VkSurfaceCapabilitiesKHR caps;CHECK(d,d->fn.GetPhysicalDeviceSurfaceCapabilitiesKHR(d->physical,d->surface,&caps),"surface capabilities");
    VkExtent2D ext=caps.currentExtent;uint32_t cw=0,ch=0;d->win->client_size(&cw,&ch);
    if(ext.width==0xFFFFFFFFu){ /* variable extent (e.g. Wayland): obey the surface's supported pixel range */
        if(!cw||!ch){d->swap_extent={0,0};return FGO_OK;}
        ext.width=std::max(caps.minImageExtent.width,std::min(cw,caps.maxImageExtent.width));
        ext.height=std::max(caps.minImageExtent.height,std::min(ch,caps.maxImageExtent.height));
    }
    if(!ext.width||!ext.height){d->swap_extent={0,0};return FGO_OK;} /* minimised: no swapchain until restored */
    uint32_t nf=0;d->fn.GetPhysicalDeviceSurfaceFormatsKHR(d->physical,d->surface,&nf,nullptr);std::vector<VkSurfaceFormatKHR> fmts(nf);d->fn.GetPhysicalDeviceSurfaceFormatsKHR(d->physical,d->surface,&nf,fmts.data());
    VkSurfaceFormatKHR chosen=fmts.empty()?VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}:fmts[0];
    for(auto &f:fmts)if((f.format==VK_FORMAT_B8G8R8A8_UNORM||f.format==VK_FORMAT_R8G8B8A8_UNORM)&&f.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR){chosen=f;break;}
    uint32_t nm=0;d->fn.GetPhysicalDeviceSurfacePresentModesKHR(d->physical,d->surface,&nm,nullptr);std::vector<VkPresentModeKHR> modes(nm);d->fn.GetPhysicalDeviceSurfacePresentModesKHR(d->physical,d->surface,&nm,modes.data());
    auto has=[&](VkPresentModeKHR m){return std::find(modes.begin(),modes.end(),m)!=modes.end();};
    /* The runtime paces presents itself (60 Hz, the game's time base); presentation must not add a second clock, so a
       non-blocking mode is preferred: mailbox (no tearing), then immediate. FGO_VK_PRESENT=fifo|mailbox|immediate. */
    const char *want=getenv("FGO_VK_PRESENT");VkPresentModeKHR mode=VK_PRESENT_MODE_FIFO_KHR;
    if(want&&!strcmp(want,"fifo"))mode=VK_PRESENT_MODE_FIFO_KHR;
    else if(want&&!strcmp(want,"immediate")&&has(VK_PRESENT_MODE_IMMEDIATE_KHR))mode=VK_PRESENT_MODE_IMMEDIATE_KHR;
    else if(has(VK_PRESENT_MODE_MAILBOX_KHR))mode=VK_PRESENT_MODE_MAILBOX_KHR;
    else if(has(VK_PRESENT_MODE_IMMEDIATE_KHR))mode=VK_PRESENT_MODE_IMMEDIATE_KHR;
    uint32_t count=std::max(3u,caps.minImageCount);if(caps.maxImageCount&&count>caps.maxImageCount)count=caps.maxImageCount;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};ci.surface=d->surface;ci.minImageCount=count;ci.imageFormat=chosen.format;ci.imageColorSpace=chosen.colorSpace;
    ci.imageExtent=ext;ci.imageArrayLayers=1;ci.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;ci.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE;
    {const char *pc=getenv("FGO_VK_PRESENT_CAPTURE");if(pc&&*pc&&(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_SRC_BIT))ci.imageUsage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;}
    /* The renderer draws upright: identity whenever the surface supports it, so the window system rotates the image (Android
       handhelds and phones with a portrait panel report a 90-degree current transform in landscape; taking it as the
       pre-transform displayed the picture sideways on the Odin 3). Desktop surfaces report identity either way. */
    ci.preTransform=(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)?VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR:caps.currentTransform;
    d->transform_mismatch=ci.preTransform!=caps.currentTransform;
    if(d->transform_mismatch)logf(d,0,"Vulkan swapchain: identity pre-transform, current surface transform 0x%x (the compositor rotates)",(unsigned)caps.currentTransform);
    ci.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;ci.presentMode=mode;ci.clipped=VK_TRUE;ci.oldSwapchain=d->swapchain;
    /* Retiring the old swapchain must preserve every outstanding present's
       payload references too, not just work covered by device idle. */
    if(d->swapchain){fgo_status completed=wait_presentations(d);if(completed)return completed;}
    VkSwapchainKHR sc;CHECK(d,d->fn.CreateSwapchainKHR(d->device,&ci,nullptr,&sc),"vkCreateSwapchainKHR");
    fgo_status retired=vk_swapchain_destroy(d,false);
    if(retired){d->fn.DestroySwapchainKHR(d->device,sc,nullptr);return retired;}
    d->swapchain=sc;d->swap_format=chosen.format;d->swap_extent=ext;d->present_mode=mode;d->swap_usage=ci.imageUsage;d->swap_dirty=true; /* until all of it is there */
    uint32_t n=0;CHECK(d,d->fn.GetSwapchainImagesKHR(d->device,sc,&n,nullptr),"swapchain image count");
    if(!n)return vk_result(d,VK_ERROR_INITIALIZATION_FAILED,"swapchain has no images");
    if(n>Swapchain::MOST)return vk_result(d,VK_ERROR_INITIALIZATION_FAILED,"swapchain has too many images");
    VkImage images[Swapchain::MOST]={};CHECK(d,d->fn.GetSwapchainImagesKHR(d->device,sc,&n,images),"swapchain images");
    d->swap.count=n;for(uint32_t i=0;i<n;++i)d->swap.pictures[i].image=images[i];
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for(uint32_t i=0;i<n;++i)CHECK(d,d->fn.CreateSemaphore(d->device,&si,nullptr,&d->swap.pictures[i].ready),"present wait semaphore");
    for(uint32_t i=0;i<=n;++i)CHECK(d,d->fn.CreateSemaphore(d->device,&si,nullptr,&d->swap.acquisitions[i].semaphore),"acquisition semaphore");
    if(d->has_present_fences){
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for(uint32_t i=0;i<n;++i)CHECK(d,d->fn.CreateFence(d->device,&fi,nullptr,&d->swap.pictures[i].shown),"present completion fence");
    }
    d->swap_dirty=false;d->swap_recreations++;
    logf(d,0,"Vulkan swapchain %ux%u, %u images, format %d, present mode %s",ext.width,ext.height,n,(int)chosen.format,
         mode==VK_PRESENT_MODE_MAILBOX_KHR?"mailbox":mode==VK_PRESENT_MODE_IMMEDIATE_KHR?"immediate":"fifo");
    vk_swapchain_made(d,cw,ch);
    return FGO_OK;
}
/* A new surface for the window's current native window (Android: after the background; any host: a lost surface). The
   swapchain goes first (its presentations completed), then the old surface; the next present makes the swapchain. */
static fgo_status renew_surface(Device *d){
    if(d->swapchain){fgo_status s=wait_presentations(d);if(s)return s;}
    fgo_status s=vk_swapchain_destroy(d,false);if(s)return s;
    if(d->surface){d->fn.DestroySurfaceKHR(d->instance,d->surface,nullptr);d->surface=VK_NULL_HANDLE;}
    CHECK(d,d->win->create_surface(d->instance,d->fn.GetInstanceProcAddr,&d->surface),"renewed surface of the presentation window");
    VkBool32 supported=VK_FALSE;CHECK(d,d->fn.GetPhysicalDeviceSurfaceSupportKHR(d->physical,d->queue_family,d->surface,&supported),"renewed surface support");
    if(!supported)return vk_result(d,VK_ERROR_SURFACE_LOST_KHR,"the renewed surface cannot be presented by the device's queue");
    d->surface_generation=d->win->surface_generation();d->surface_lost=false;d->swap_dirty=true;d->surface_renewals++;
    logf(d,0,"Vulkan surface renewed (window generation %u, renewal %llu)",d->surface_generation,(unsigned long long)d->surface_renewals);
    return FGO_OK;
}
fgo_status vk_swapchain_present(Device *d,VkImage image,VkFormat format,uint32_t width,uint32_t height,bool *presented){
    *presented=false;
    uint32_t cw=0,ch=0;d->win->client_size(&cw,&ch);
    if(!cw||!ch||d->win->minimized()){return vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);} /* minimised: the frame is rendered, not shown */
    if(d->surface_lost||d->win->surface_generation()!=d->surface_generation){fgo_status s=renew_surface(d);if(s)return s;}
    if(d->swap_dirty||!d->swapchain||d->swap_extent.width!=cw||d->swap_extent.height!=ch){fgo_status s=vk_swapchain_create(d);if(s)return s;if(!d->swapchain)return vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);}
    uint32_t acquisition=d->acquire_next;
    if(d->swap.acquisitions[acquisition].serial>d->completed){fgo_status s=vk_wait(d,d->swap.acquisitions[acquisition].serial,UINT64_MAX,nullptr);if(s)return s;}
    VkSemaphore acquired=d->swap.acquisitions[acquisition].semaphore;d->acquire_next=(acquisition+1)%(d->swap.count+1);
    uint32_t index=0;VkResult r=d->fn.AcquireNextImageKHR(d->device,d->swapchain,UINT64_MAX,acquired,VK_NULL_HANDLE,&index);
    if(r==VK_ERROR_OUT_OF_DATE_KHR){d->swap_dirty=true;return vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);}
    if(r==VK_ERROR_SURFACE_LOST_KHR){d->surface_lost=true;return vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);}
    if(r!=VK_SUCCESS&&r!=VK_SUBOPTIMAL_KHR)return vk_result(d,r,"vkAcquireNextImageKHR");
    if(r==VK_SUBOPTIMAL_KHR&&!d->transform_mismatch)d->swap_dirty=true;
    if(d->has_present_fences){
        fgo_status s=wait_present_fence(d,index);if(s)return s;
        CHECK(d,d->fn.ResetFences(d->device,1,&d->swap.pictures[index].shown),"reset completed present fence");
    }
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;vk_end_rendering(d);
    VkImage dst=d->swap.pictures[index].image;
    VkImageMemoryBarrier2 b[2]={{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2},{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}};
    b[0].srcStageMask=VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;b[0].dstStageMask=VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;b[0].dstAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b[0].oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;b[0].newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;b[0].image=dst;b[0].subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    b[1].srcStageMask=VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;b[1].srcAccessMask=VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;b[1].dstStageMask=VK_PIPELINE_STAGE_2_BLIT_BIT;b[1].dstAccessMask=VK_ACCESS_2_TRANSFER_READ_BIT;
    b[1].oldLayout=VK_IMAGE_LAYOUT_GENERAL;b[1].newLayout=VK_IMAGE_LAYOUT_GENERAL;b[1].image=image;b[1].subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=2;di.pImageMemoryBarriers=b;d->fn.CmdPipelineBarrier2(cmd,&di);d->barriers++;
    const fgo_presentation_rect view=d->preserve_aspect?fgo_presentation_fit(width,height,d->swap_extent.width,d->swap_extent.height):
        fgo_presentation_rect{0,0,d->swap_extent.width,d->swap_extent.height};
    if(view.x||view.y||view.width!=d->swap_extent.width||view.height!=d->swap_extent.height){
        VkClearColorValue black{};black.float32[3]=1.0f;VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        d->fn.CmdClearColorImage(cmd,dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&black,1,&range);
        VkMemoryBarrier2 order{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};order.srcStageMask=VK_PIPELINE_STAGE_2_CLEAR_BIT;order.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        order.dstStageMask=VK_PIPELINE_STAGE_2_BLIT_BIT;order.dstAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
        VkDependencyInfo after_clear{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};after_clear.memoryBarrierCount=1;after_clear.pMemoryBarriers=&order;d->fn.CmdPipelineBarrier2(cmd,&after_clear);d->barriers++;
    }
    /* presentation scaler: target only the content rectangle; the inverse input
       transform uses this same geometry, with bars excluded from new presses. */
    {uint32_t sw=0,sh=0;VkImage scaled=vk_scaler_scale(d,image,format,width,height,view.width,view.height,&sw,&sh);
     if(scaled){image=scaled;width=sw;height=sh;}}
    /* the guest's frame has its origin at the bottom left (row 0 is the bottom): flipped onto the top-left swapchain */
    VkImageBlit bl{};bl.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};bl.srcOffsets[0]={0,0,0};bl.srcOffsets[1]={(int32_t)width,(int32_t)height,1};
    bl.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};bl.dstOffsets[0]={(int32_t)view.x,(int32_t)(view.y+view.height),0};bl.dstOffsets[1]={(int32_t)(view.x+view.width),(int32_t)view.y,1};
    const bool scaled=width!=view.width||height!=view.height;
    d->fn.CmdBlitImage(cmd,image,VK_IMAGE_LAYOUT_GENERAL,dst,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&bl,scaled?VK_FILTER_LINEAR:VK_FILTER_NEAREST);
    /* the in-game overlay over the picture, inside the content rectangle (vk_overlay.cpp); optionally captured with it */
    VkImageLayout shown_layout=vk_overlay_draw(d,cmd,dst,(int32_t)view.x,(int32_t)view.y,view.width,view.height);
    if(vk_overlay_wants_capture(d,d->present_count+1))shown_layout=vk_overlay_capture(d,cmd,dst,shown_layout,d->present_count+1);
    VkImageMemoryBarrier2 p{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};p.srcStageMask=VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;p.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
    if(shown_layout!=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL){p.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;p.srcAccessMask=VK_ACCESS_2_MEMORY_WRITE_BIT|VK_ACCESS_2_MEMORY_READ_BIT;}
    /* the transition to PRESENT_SRC must complete before the semaphore presentation waits on is signalled (its signal
       scope is ALL_COMMANDS): a NONE destination leaves the layout write unordered with the present (synchronization
       validation: PRESENT_AFTER_WRITE) */
    p.dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;p.oldLayout=shown_layout;p.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;p.image=dst;p.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&p;d->fn.CmdPipelineBarrier2(cmd,&di);d->barriers++;
    fgo_status s=vk_submit(d,acquired,d->swap.pictures[index].ready);if(s)return s;
    d->swap.acquisitions[acquisition].serial=d->serial;
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};pi.waitSemaphoreCount=1;pi.pWaitSemaphores=&d->swap.pictures[index].ready;pi.swapchainCount=1;pi.pSwapchains=&d->swapchain;pi.pImageIndices=&index;
    VkSwapchainPresentFenceInfoEXT fence{VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT};
    if(d->has_present_fences){fence.swapchainCount=1;fence.pFences=&d->swap.pictures[index].shown;pi.pNext=&fence;}
    vk_recorder_wait_submitted(d,d->serial); /* the frame's submission (it signals the semaphore presentation waits on) */
    VkResult recording=vk_recorder_failure(d);if(recording!=VK_SUCCESS)return vk_result(d,recording,"presentation submission on recording thread");
    r=d->fn.QueuePresentKHR(d->queue,&pi);
    /* OUT_OF_DATE/SURFACE_LOST still enqueue the present's queue operations.
       OOM guarantees no referenced synchronization state changed. A lost
       device reports failure through its ordinary cleanup path. */
    if(d->has_present_fences){
        if(r==VK_SUCCESS||r==VK_SUBOPTIMAL_KHR||r==VK_ERROR_OUT_OF_DATE_KHR||r==VK_ERROR_SURFACE_LOST_KHR||
           r==VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT){
            d->swap.pictures[index].pending=1;d->present_fence_submissions++;
        }else if(r!=VK_ERROR_OUT_OF_HOST_MEMORY&&r!=VK_ERROR_OUT_OF_DEVICE_MEMORY&&r!=VK_ERROR_DEVICE_LOST){
            d->present_fence_errors++;
            logf(d,2,"Vulkan present result %d has no proven enqueued completion fence; no wait on an unsubmitted fence",(int)r);
        }
    }
    if(r==VK_SUBOPTIMAL_KHR&&d->transform_mismatch)r=VK_SUCCESS; /* the chosen identity transform, not a changed surface */
    if(r==VK_ERROR_OUT_OF_DATE_KHR||r==VK_SUBOPTIMAL_KHR){d->swap_dirty=true;r=VK_SUCCESS;}
    if(r==VK_ERROR_SURFACE_LOST_KHR){d->surface_lost=true;return FGO_OK;} /* not shown; the next present renews the surface */
    if(r!=VK_SUCCESS)return vk_result(d,r,"vkQueuePresentKHR");
    vk_scaler_after_submit(d);d->present_count++;vk_overlay_after_present(d,d->capture_dir.c_str());
    *presented=true;return FGO_OK;
}
}
