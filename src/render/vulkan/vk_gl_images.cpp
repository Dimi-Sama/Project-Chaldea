/* Vulkan renderer, guest executor: a texture's image, the pixels the game gives it, its views, and samplers (vk_gl.h).
 * vk_gl_rust.cpp has the same functions over the Rust ones (src/runtime-rs/src/vulkan/images.rs). */
#include "vk_gl.h"
#include <algorithm>

namespace fgovk {
/* ---------------------------------------------------------------- formats */
struct FormatInfo { uint32_t gl; VkFormat vk; bool depth,stencil,compressed; };
static const FormatInfo FORMATS[]={
    {0x8058,VK_FORMAT_R8G8B8A8_UNORM,0,0,0},{0x8C43,VK_FORMAT_R8G8B8A8_SRGB,0,0,0},{0x8056,VK_FORMAT_R8G8B8A8_UNORM,0,0,0} /* RGBA4: widened exactly */,
    {0x8059,VK_FORMAT_A2B10G10R10_UNORM_PACK32,0,0,0},{0x8229,VK_FORMAT_R8_UNORM,0,0,0},{0x822A,VK_FORMAT_R16_UNORM,0,0,0},{0x822B,VK_FORMAT_R8G8_UNORM,0,0,0},
    {0x822C,VK_FORMAT_R16G16_UNORM,0,0,0},{0x822D,VK_FORMAT_R16_SFLOAT,0,0,0},{0x822E,VK_FORMAT_R32_SFLOAT,0,0,0},{0x822F,VK_FORMAT_R16G16_SFLOAT,0,0,0},
    {0x8230,VK_FORMAT_R32G32_SFLOAT,0,0,0},{0x8231,VK_FORMAT_R8_SINT,0,0,0},{0x8232,VK_FORMAT_R8_UINT,0,0,0},{0x8233,VK_FORMAT_R16_SINT,0,0,0},{0x8234,VK_FORMAT_R16_UINT,0,0,0},
    {0x8235,VK_FORMAT_R32_SINT,0,0,0},{0x8236,VK_FORMAT_R32_UINT,0,0,0},{0x8237,VK_FORMAT_R8G8_SINT,0,0,0},{0x8238,VK_FORMAT_R8G8_UINT,0,0,0},
    {0x8239,VK_FORMAT_R16G16_SINT,0,0,0},{0x823A,VK_FORMAT_R16G16_UINT,0,0,0},{0x823B,VK_FORMAT_R32G32_SINT,0,0,0},{0x823C,VK_FORMAT_R32G32_UINT,0,0,0},
    {0x8814,VK_FORMAT_R32G32B32A32_SFLOAT,0,0,0},{0x881A,VK_FORMAT_R16G16B16A16_SFLOAT,0,0,0},{0x8C3A,VK_FORMAT_B10G11R11_UFLOAT_PACK32,0,0,0},
    {0x8D70,VK_FORMAT_R32G32B32A32_UINT,0,0,0},{0x8D82,VK_FORMAT_R32G32B32A32_SINT,0,0,0},{0x8D76,VK_FORMAT_R16G16B16A16_UINT,0,0,0},{0x8D88,VK_FORMAT_R16G16B16A16_SINT,0,0,0},
    {0x8D7C,VK_FORMAT_R8G8B8A8_UINT,0,0,0},{0x8D8E,VK_FORMAT_R8G8B8A8_SINT,0,0,0},{0x805B,VK_FORMAT_R16G16B16A16_UNORM,0,0,0},{0x8F97,VK_FORMAT_R8G8B8A8_SNORM,0,0,0},
    {0x8CAC,VK_FORMAT_D32_SFLOAT,1,0,0},{0x8CAD,VK_FORMAT_D32_SFLOAT_S8_UINT,1,1,0},{0x81A5,VK_FORMAT_D16_UNORM,1,0,0},{0x81A6,VK_FORMAT_X8_D24_UNORM_PACK32,1,0,0},
    {0x88F0,VK_FORMAT_D24_UNORM_S8_UINT,1,1,0},{0x8D48,VK_FORMAT_S8_UINT,0,1,0},
    {0x83F0,VK_FORMAT_BC1_RGB_UNORM_BLOCK,0,0,1},{0x83F1,VK_FORMAT_BC1_RGBA_UNORM_BLOCK,0,0,1},{0x83F2,VK_FORMAT_BC2_UNORM_BLOCK,0,0,1},{0x83F3,VK_FORMAT_BC3_UNORM_BLOCK,0,0,1},
    {0x8C4C,VK_FORMAT_BC1_RGB_SRGB_BLOCK,0,0,1},{0x8C4D,VK_FORMAT_BC1_RGBA_SRGB_BLOCK,0,0,1},{0x8C4E,VK_FORMAT_BC2_SRGB_BLOCK,0,0,1},{0x8C4F,VK_FORMAT_BC3_SRGB_BLOCK,0,0,1},
    {0x8DBB,VK_FORMAT_BC4_UNORM_BLOCK,0,0,1},{0x8DBC,VK_FORMAT_BC4_SNORM_BLOCK,0,0,1},{0x8DBD,VK_FORMAT_BC5_UNORM_BLOCK,0,0,1},{0x8DBE,VK_FORMAT_BC5_SNORM_BLOCK,0,0,1},
    {0x8E8C,VK_FORMAT_BC7_UNORM_BLOCK,0,0,1},{0x8E8D,VK_FORMAT_BC7_SRGB_BLOCK,0,0,1},{0x8E8E,VK_FORMAT_BC6H_SFLOAT_BLOCK,0,0,1},{0x8E8F,VK_FORMAT_BC6H_UFLOAT_BLOCK,0,0,1}};
VkFormat vk_format_of(uint32_t internal,bool *depth,bool *stencil,bool *compressed,bool *rgba4){
    for(auto &f:FORMATS)if(f.gl==internal){if(depth)*depth=f.depth;if(stencil)*stencil=f.stencil;if(compressed)*compressed=f.compressed;if(rgba4)*rgba4=internal==0x8056;return f.vk;}
    return VK_FORMAT_UNDEFINED;
}
static uint32_t texel_bytes(VkFormat f){
    switch(f){
    case VK_FORMAT_R8_UNORM:case VK_FORMAT_R8_SINT:case VK_FORMAT_R8_UINT:case VK_FORMAT_S8_UINT:return 1;
    case VK_FORMAT_R8G8_UNORM:case VK_FORMAT_R8G8_SINT:case VK_FORMAT_R8G8_UINT:case VK_FORMAT_R16_UNORM:case VK_FORMAT_R16_SFLOAT:case VK_FORMAT_R16_SINT:case VK_FORMAT_R16_UINT:case VK_FORMAT_D16_UNORM:return 2;
    case VK_FORMAT_R16G16B16A16_SFLOAT:case VK_FORMAT_R16G16B16A16_UINT:case VK_FORMAT_R16G16B16A16_SINT:case VK_FORMAT_R16G16B16A16_UNORM:case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32_SINT:case VK_FORMAT_R32G32_UINT:case VK_FORMAT_D32_SFLOAT_S8_UINT:return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:case VK_FORMAT_R32G32B32A32_UINT:case VK_FORMAT_R32G32B32A32_SINT:return 16;
    default:return 4;
    }
}
static uint32_t block_bytes(VkFormat f){
    switch(f){case VK_FORMAT_BC1_RGB_UNORM_BLOCK:case VK_FORMAT_BC1_RGBA_UNORM_BLOCK:case VK_FORMAT_BC1_RGB_SRGB_BLOCK:case VK_FORMAT_BC1_RGBA_SRGB_BLOCK:
        case VK_FORMAT_BC4_UNORM_BLOCK:case VK_FORMAT_BC4_SNORM_BLOCK:return 8;default:return 16;}
}
bool integer_format(VkFormat f){
    switch(f){case VK_FORMAT_R8_SINT:case VK_FORMAT_R8_UINT:case VK_FORMAT_R16_SINT:case VK_FORMAT_R16_UINT:case VK_FORMAT_R32_SINT:case VK_FORMAT_R32_UINT:
        case VK_FORMAT_R8G8_SINT:case VK_FORMAT_R8G8_UINT:case VK_FORMAT_R16G16_SINT:case VK_FORMAT_R16G16_UINT:case VK_FORMAT_R32G32_SINT:case VK_FORMAT_R32G32_UINT:
        case VK_FORMAT_R32G32B32A32_UINT:case VK_FORMAT_R32G32B32A32_SINT:case VK_FORMAT_R16G16B16A16_UINT:case VK_FORMAT_R16G16B16A16_SINT:case VK_FORMAT_R8G8B8A8_UINT:
        case VK_FORMAT_R8G8B8A8_SINT:case VK_FORMAT_S8_UINT:return true;default:return false;}
}

VkImageViewType image_view_type(uint32_t target){
    switch(target){case GL_TEXTURE_1D:return VK_IMAGE_VIEW_TYPE_1D;case GL_TEXTURE_1D_ARRAY:return VK_IMAGE_VIEW_TYPE_1D_ARRAY;case GL_TEXTURE_3D:return VK_IMAGE_VIEW_TYPE_3D;
        case GL_TEXTURE_CUBE_MAP:return VK_IMAGE_VIEW_TYPE_CUBE;case GL_TEXTURE_CUBE_MAP_ARRAY:return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;case GL_TEXTURE_2D_ARRAY:return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        default:return VK_IMAGE_VIEW_TYPE_2D;}
}
static void image_to_general(GLExec *e,VkImage image,VkImageAspectFlags aspect){
    Device *d=e->d;VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return;vk_end_rendering(d);
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};b.srcStageMask=VK_PIPELINE_STAGE_2_NONE;
    b.dstStageMask=VK_PIPELINE_STAGE_2_ALL_GRAPHICS_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    b.dstAccessMask=VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;b.newLayout=VK_IMAGE_LAYOUT_GENERAL;b.image=image;
    b.subresourceRange={aspect,0,VK_REMAINING_MIP_LEVELS,0,VK_REMAINING_ARRAY_LAYERS};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&b;d->fn.CmdPipelineBarrier2(cmd,&di);d->barriers++;
}

fgo_status image_create(GLExec *e,Texture *t,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t depth){
    Device *d=e->d;
    bool dep=false,sten=false,comp=false,rgba4=false;VkFormat f=vk_format_of(internal,&dep,&sten,&comp,&rgba4);
    if(f==VK_FORMAT_UNDEFINED){gl_note(e,"tex-format","texture internal format 0x%x has no Vulkan mapping",internal);return FGO_UNAVAILABLE;}
    if(f==VK_FORMAT_D24_UNORM_S8_UINT||f==VK_FORMAT_X8_D24_UNORM_PACK32){VkFormatProperties fp;d->fn.GetPhysicalDeviceFormatProperties(d->physical,f,&fp);
        if(!(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT))f=f==VK_FORMAT_D24_UNORM_S8_UINT?VK_FORMAT_D32_SFLOAT_S8_UINT:VK_FORMAT_D32_SFLOAT;}
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    uint32_t layers=1;VkImageType type=VK_IMAGE_TYPE_2D;
    switch(t->target){
    case GL_TEXTURE_1D:type=VK_IMAGE_TYPE_1D;h=1;break;
    case GL_TEXTURE_1D_ARRAY:type=VK_IMAGE_TYPE_1D;layers=h;h=1;break;
    case GL_TEXTURE_3D:type=VK_IMAGE_TYPE_3D;break;
    case GL_TEXTURE_CUBE_MAP:layers=6;ci.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;depth=1;break;
    case GL_TEXTURE_CUBE_MAP_ARRAY:layers=depth;ci.flags|=VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;depth=1;break;
    case GL_TEXTURE_2D_ARRAY:layers=depth;depth=1;break;
    case GL_TEXTURE_2D:case GL_TEXTURE_RECTANGLE:depth=1;break;
    default:gl_note(e,"tex-target","texture storage for target 0x%x",t->target);return FGO_UNAVAILABLE;}
    if(!w||!h||!depth||!layers||!levels)return gl_fail(e,"texture storage with a zero dimension");
    VkFormatProperties fp;d->fn.GetPhysicalDeviceFormatProperties(d->physical,f,&fp);
    VkImageUsageFlags usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(dep||sten)usage|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    else if(!comp){
        if(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        ci.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT|VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        if(texel_bytes(f)==4||texel_bytes(f)==8||texel_bytes(f)==16||(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT))usage|=VK_IMAGE_USAGE_STORAGE_BIT;
    }
    ci.imageType=type;ci.format=f;ci.extent={w,h,depth};ci.mipLevels=levels;ci.arrayLayers=layers;ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=usage;
    VkResult r=d->fn.CreateImage(d->device,&ci,nullptr,&t->image);
    if(r!=VK_SUCCESS&&(usage&VK_IMAGE_USAGE_STORAGE_BIT)){ci.usage&=~VK_IMAGE_USAGE_STORAGE_BIT;r=d->fn.CreateImage(d->device,&ci,nullptr,&t->image);}
    if(r!=VK_SUCCESS)return vk_result(d,r,"vkCreateImage (texture)");
    VkMemoryRequirements req;d->fn.GetImageMemoryRequirements(d->device,t->image,&req);
    if(!vk_allocate(d,POOL_IMAGE,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),&t->mem,false)){
        d->fn.DestroyImage(d->device,t->image,nullptr);t->image=VK_NULL_HANDLE;gl_note(e,"tex-memory","no device memory for a %ux%ux%u texture",w,h,depth);return FGO_UNAVAILABLE;}
    d->fn.BindImageMemory(d->device,t->image,t->mem.memory,t->mem.offset);
    t->allocated=true;t->format=f;t->internal=internal;t->width=w;t->height=h;t->depth=depth;t->layers=layers;t->levels=levels;
    t->depth_format=dep;t->stencil_format=sten;t->compressed=comp;t->rgba4=rgba4;
    t->aspect=dep||sten?((dep?VK_IMAGE_ASPECT_DEPTH_BIT:0)|(sten?VK_IMAGE_ASPECT_STENCIL_BIT:0)):VK_IMAGE_ASPECT_COLOR_BIT;
    t->view_type=image_view_type(t->target);t->generation++;
    image_to_general(e,t->image,t->aspect);
    e->stats.images++;
    return FGO_OK;
}

/* ---- client pixel data -> the image's texel layout (GL's own conversion rules; exact) */
static uint32_t components_of(uint32_t format){
    switch(format){case GL_RED:case GL_RED_INTEGER:case GL_DEPTH_COMPONENT:case GL_STENCIL_INDEX:case GL_ALPHA:return 1;case GL_RG:case GL_RG_INTEGER:return 2;
        case GL_RGB:case GL_BGR:return 3;default:return 4;}
}
static uint32_t pixel_bytes(uint32_t format,uint32_t type){
    switch(type){case GL_UNSIGNED_SHORT_4_4_4_4:case GL_UNSIGNED_SHORT_4_4_4_4_REV:case 0x8363:case 0x8364:return 2;
        case GL_UNSIGNED_INT_8_8_8_8_REV:case 0x8035:case GL_UNSIGNED_INT_2_10_10_10_REV:case GL_UNSIGNED_INT_10F_11F_11F_REV:case GL_UNSIGNED_INT_24_8:case 0x8C3E:return 4;
        case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:return 8;default:break;}
    uint32_t c=components_of(format),s=type==GL_UNSIGNED_BYTE||type==GL_BYTE?1:type==GL_UNSIGNED_SHORT||type==GL_SHORT||type==GL_HALF_FLOAT?2:4;
    return c*s;
}
static uint16_t f32_to_f16(float v){
    uint32_t x;memcpy(&x,&v,4);uint32_t sign=(x>>16)&0x8000;int32_t ex=(int32_t)((x>>23)&0xff)-127+15;uint32_t m=x&0x7fffff;
    if(((x>>23)&0xff)==0xff)return (uint16_t)(sign|0x7c00|(m?0x200:0));
    if(ex>=31)return (uint16_t)(sign|0x7c00);
    if(ex<=0){if(ex<-10)return (uint16_t)sign;m|=0x800000;uint32_t shift=(uint32_t)(14-ex);uint32_t h=m>>shift;uint32_t rem=m&((1u<<shift)-1),half=1u<<(shift-1);if(rem>half||(rem==half&&(h&1)))h++;return (uint16_t)(sign|h);}
    uint32_t h=((uint32_t)ex<<10)|(m>>13);uint32_t rem=m&0x1fff;if(rem>0x1000||(rem==0x1000&&(h&1)))h++;return (uint16_t)(sign|h);
}
/* Converts one row of w pixels. Returns false when the combination is not one GL defines for this texture's storage here. */
static bool convert_row(const Texture *t,uint32_t format,uint32_t type,const uint8_t *src,uint8_t *dst,uint32_t w){
    const VkFormat f=t->format;const uint32_t pb=pixel_bytes(format,type),tb=texel_bytes(f);
    if(t->rgba4){ /* storage RGBA4 widened to RGBA8: each 4-bit value n becomes n*17 (= n/15 exactly) */
        for(uint32_t i=0;i<w;++i){uint8_t r,g,b,a;
            if(type==GL_UNSIGNED_SHORT_4_4_4_4_REV&&format==GL_BGRA){uint16_t v=(uint16_t)(src[2*i]|(src[2*i+1]<<8));b=v&15;g=(v>>4)&15;r=(v>>8)&15;a=(v>>12)&15;}
            else if(type==GL_UNSIGNED_SHORT_4_4_4_4_REV&&format==GL_RGBA){uint16_t v=(uint16_t)(src[2*i]|(src[2*i+1]<<8));r=v&15;g=(v>>4)&15;b=(v>>8)&15;a=(v>>12)&15;}
            else if(type==GL_UNSIGNED_SHORT_4_4_4_4&&format==GL_RGBA){uint16_t v=(uint16_t)(src[2*i]|(src[2*i+1]<<8));a=v&15;b=(v>>4)&15;g=(v>>8)&15;r=(v>>12)&15;}
            else if(type==GL_UNSIGNED_BYTE&&(format==GL_RGBA||format==GL_BGRA)){const uint8_t *p=src+4*i;auto q=[](uint8_t x){return (uint8_t)((x*15+127)/255);};
                r=q(p[format==GL_RGBA?0:2]);g=q(p[1]);b=q(p[format==GL_RGBA?2:0]);a=q(p[3]);}
            else return false;
            dst[4*i]=(uint8_t)(r*17);dst[4*i+1]=(uint8_t)(g*17);dst[4*i+2]=(uint8_t)(b*17);dst[4*i+3]=(uint8_t)(a*17);}
        return true;}
    auto direct=[&](){memcpy(dst,src,(size_t)w*tb);return true;};
    switch(f){
    case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:case VK_FORMAT_R8G8B8A8_UINT:case VK_FORMAT_R8G8B8A8_SINT:case VK_FORMAT_R8G8B8A8_SNORM:
        if((format==GL_RGBA||format==GL_RGBA_INTEGER)&&(type==GL_UNSIGNED_BYTE||type==GL_BYTE||type==GL_UNSIGNED_INT_8_8_8_8_REV))return direct();
        if(format==GL_BGRA&&(type==GL_UNSIGNED_BYTE||type==GL_UNSIGNED_INT_8_8_8_8_REV)){for(uint32_t i=0;i<w;++i){dst[4*i]=src[4*i+2];dst[4*i+1]=src[4*i+1];dst[4*i+2]=src[4*i];dst[4*i+3]=src[4*i+3];}return true;}
        if(format==GL_RGB&&type==GL_UNSIGNED_BYTE){for(uint32_t i=0;i<w;++i){dst[4*i]=src[3*i];dst[4*i+1]=src[3*i+1];dst[4*i+2]=src[3*i+2];dst[4*i+3]=255;}return true;}
        if(format==GL_BGR&&type==GL_UNSIGNED_BYTE){for(uint32_t i=0;i<w;++i){dst[4*i]=src[3*i+2];dst[4*i+1]=src[3*i+1];dst[4*i+2]=src[3*i];dst[4*i+3]=255;}return true;}
        if(format==GL_RED&&type==GL_UNSIGNED_BYTE){for(uint32_t i=0;i<w;++i){dst[4*i]=src[i];dst[4*i+1]=0;dst[4*i+2]=0;dst[4*i+3]=255;}return true;}
        return false;
    case VK_FORMAT_R8_UNORM:case VK_FORMAT_R8_UINT:case VK_FORMAT_R8_SINT:
        if((format==GL_RED||format==GL_RED_INTEGER||format==GL_ALPHA)&&(type==GL_UNSIGNED_BYTE||type==GL_BYTE))return direct();return false;
    case VK_FORMAT_R8G8_UNORM:case VK_FORMAT_R8G8_UINT:case VK_FORMAT_R8G8_SINT:
        if((format==GL_RG||format==GL_RG_INTEGER)&&(type==GL_UNSIGNED_BYTE||type==GL_BYTE))return direct();return false;
    case VK_FORMAT_R16_UNORM:case VK_FORMAT_R16_UINT:case VK_FORMAT_R16_SINT:
        if((format==GL_RED||format==GL_RED_INTEGER)&&(type==GL_UNSIGNED_SHORT||type==GL_SHORT))return direct();return false;
    case VK_FORMAT_R16G16_UNORM:case VK_FORMAT_R16G16_UINT:case VK_FORMAT_R16G16_SINT:
        if((format==GL_RG||format==GL_RG_INTEGER)&&(type==GL_UNSIGNED_SHORT||type==GL_SHORT))return direct();return false;
    case VK_FORMAT_R16G16B16A16_UNORM:case VK_FORMAT_R16G16B16A16_UINT:case VK_FORMAT_R16G16B16A16_SINT:
        if((format==GL_RGBA||format==GL_RGBA_INTEGER)&&(type==GL_UNSIGNED_SHORT||type==GL_SHORT))return direct();return false;
    case VK_FORMAT_R16_SFLOAT:case VK_FORMAT_R16G16_SFLOAT:case VK_FORMAT_R16G16B16A16_SFLOAT:{
        uint32_t c=f==VK_FORMAT_R16_SFLOAT?1:f==VK_FORMAT_R16G16_SFLOAT?2:4;
        if(components_of(format)==c&&type==GL_HALF_FLOAT)return direct();
        if(type==GL_FLOAT&&components_of(format)<=c){uint32_t sc=components_of(format);
            for(uint32_t i=0;i<w;++i)for(uint32_t k=0;k<c;++k){float v=k<sc?((const float*)src)[i*sc+k]:(k==3?1.0f:0.0f);((uint16_t*)dst)[i*c+k]=f32_to_f16(v);}return true;}
        return false;}
    case VK_FORMAT_R32_SFLOAT:case VK_FORMAT_R32G32_SFLOAT:case VK_FORMAT_R32G32B32A32_SFLOAT:{
        uint32_t c=tb/4;if(type==GL_FLOAT&&components_of(format)==c)return direct();
        if(type==GL_FLOAT&&format==GL_RGB&&c==4){for(uint32_t i=0;i<w;++i){memcpy(dst+16*i,src+12*i,12);float one=1.0f;memcpy(dst+16*i+12,&one,4);}return true;}
        return false;}
    case VK_FORMAT_R32_UINT:case VK_FORMAT_R32_SINT:case VK_FORMAT_R32G32_UINT:case VK_FORMAT_R32G32_SINT:case VK_FORMAT_R32G32B32A32_UINT:case VK_FORMAT_R32G32B32A32_SINT:
        if((type==GL_UNSIGNED_INT||type==GL_INT)&&components_of(format)*4==tb)return direct();return false;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:if(format==GL_RGBA&&type==GL_UNSIGNED_INT_2_10_10_10_REV)return direct();return false;
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:if(format==GL_RGB&&type==GL_UNSIGNED_INT_10F_11F_11F_REV)return direct();return false;
    case VK_FORMAT_D32_SFLOAT:if(format==GL_DEPTH_COMPONENT&&type==GL_FLOAT)return direct();return false;
    default:return false;
    }
    (void)pb;
}

fgo_status image_upload(GLExec *e,Texture *t,uint32_t level,int32_t x,int32_t y,int32_t z,uint32_t w,uint32_t h,uint32_t dd,uint32_t format,uint32_t type,const void *pixels,uint64_t csize,bool compressed){
    Device *d=e->d;
    if(!t||!t->allocated)return gl_fail(e,"upload to a texture without storage");
    if(t->root)return gl_fail(e,"upload through a texture view");
    if(!w||!h||!dd)return FGO_OK;
    if(!pixels)return gl_fail(e,"texture upload without client data (pixel unpack buffers are not used by the image)");
    if(level>=t->levels)return gl_fail(e,"upload to a missing mip level");
    const bool layered=t->target==GL_TEXTURE_CUBE_MAP||t->target==GL_TEXTURE_2D_ARRAY||t->target==GL_TEXTURE_CUBE_MAP_ARRAY||t->target==GL_TEXTURE_1D_ARRAY;
    uint32_t base_layer=0,layer_count=1;int32_t oz=0;uint32_t ext_d=1;
    if(t->target==GL_TEXTURE_3D){oz=z;ext_d=dd;}
    else if(t->target==GL_TEXTURE_1D_ARRAY){base_layer=(uint32_t)y;layer_count=h;y=0;h=1;}
    else if(layered){base_layer=(uint32_t)z;layer_count=dd;}
    uint64_t bytes;uint64_t row_bytes,rows;
    if(compressed){
        if(!t->compressed)return gl_fail(e,"compressed upload to an uncompressed texture");
        uint32_t bw=(w+3)/4,bh=(h+3)/4;row_bytes=(uint64_t)bw*block_bytes(t->format);rows=(uint64_t)bh*dd;bytes=row_bytes*rows;
        if(csize&&csize<bytes)return gl_fail(e,"compressed image size smaller than the region");
    }else{
        if(t->compressed)return gl_fail(e,"uncompressed upload to a compressed texture");
        row_bytes=(uint64_t)w*texel_bytes(t->format);rows=(uint64_t)h*dd;bytes=row_bytes*rows;
    }
    VkBuffer staging;uint64_t soff;void *mapped;
    if(!vk_ring_alloc(d,bytes,16,&staging,&soff,&mapped))return FGO_UNAVAILABLE;
    if(compressed)memcpy(mapped,pixels,(size_t)bytes);
    else{
        const uint32_t pb=pixel_bytes(format,type);
        const uint32_t row_len=e->s.unpack_row_length?e->s.unpack_row_length:w;
        const uint64_t src_row=((uint64_t)row_len*pb+e->s.unpack_alignment-1)/e->s.unpack_alignment*e->s.unpack_alignment;
        const uint64_t img_h=e->s.unpack_image_height?e->s.unpack_image_height:h;
        const uint8_t *src=(const uint8_t*)pixels+(uint64_t)e->s.unpack_skip_rows*src_row+(uint64_t)e->s.unpack_skip_pixels*pb;
        uint8_t *dst=(uint8_t*)mapped;
        for(uint32_t k=0;k<dd;++k)for(uint32_t r=0;r<h;++r)
            if(!convert_row(t,format,type,src+(k*img_h+r)*src_row,dst+((uint64_t)k*h+r)*row_bytes,w)){
                gl_note(e,"tex-convert","texture upload format 0x%x type 0x%x into internal format 0x%x is not converted",format,type,t->internal);return FGO_UNAVAILABLE;}
    }
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return FGO_DRIVER_ERROR;
    tex_barrier_before_transfer(e);
    VkBufferImageCopy c{};c.bufferOffset=soff;
    c.imageSubresource={t->aspect&(VK_IMAGE_ASPECT_COLOR_BIT|VK_IMAGE_ASPECT_DEPTH_BIT),level,base_layer,layer_count};
    c.imageOffset={x,y,oz};c.imageExtent={w,h,ext_d};
    if(compressed){ /* the region may end at the level's edge only: clip to the mip extent */
        uint32_t lw=std::max(1u,t->width>>level),lh=std::max(1u,t->height>>level);
        c.imageExtent.width=std::min(w,lw-(uint32_t)x);c.imageExtent.height=std::min(h,lh-(uint32_t)y);
        c.bufferRowLength=(w+3)/4*4;c.bufferImageHeight=(h+3)/4*4;}
    d->fn.CmdCopyBufferToImage(cmd,staging,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&c);
    tex_barrier_after_transfer(e);
    e->stats.texture_uploads++;e->stats.texture_upload_bytes+=bytes;
    return FGO_OK;
}

/* ---------------------------------------------------------------- views */
static Texture *root_of(Texture *t){return t->root?t->root:t;}
VkImageView image_view(GLExec *e,Texture *t,uint32_t level,uint32_t level_count,uint32_t layer,uint32_t layer_count,VkImageViewType type,VkImageAspectFlags aspect,VkFormat format){
    Device *d=e->d;
    VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};ci.image=root_of(t)->image;ci.viewType=type;ci.format=format;
    ci.subresourceRange={aspect,level,level_count,layer,layer_count};
    VkImageViewUsageCreateInfo uci{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
    /* a view keeps only the usages its format supports (the image was created with extended usage) */
    VkFormatProperties fp;d->fn.GetPhysicalDeviceFormatProperties(d->physical,format,&fp);
    VkImageUsageFlags u=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)u|=VK_IMAGE_USAGE_SAMPLED_BIT;
    if(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)u|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)u|=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if(fp.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)u|=VK_IMAGE_USAGE_STORAGE_BIT;
    uci.usage=u;if(!root_of(t)->compressed&&!root_of(t)->depth_format&&!root_of(t)->stencil_format)ci.pNext=&uci;
    VkImageView v;if(d->fn.CreateImageView(d->device,&ci,nullptr,&v)!=VK_SUCCESS){gl_note(e,"view-fail","image view (format %d type %d) refused by the driver",(int)format,(int)type);return VK_NULL_HANDLE;}
    e->stats.image_views++;return v;
}
static VkComponentSwizzle swz(uint32_t gl,VkComponentSwizzle self){
    switch(gl){case 0x1903:return VK_COMPONENT_SWIZZLE_R;case 0x1904:return VK_COMPONENT_SWIZZLE_G;case 0x1905:return VK_COMPONENT_SWIZZLE_B;case 0x1906:return VK_COMPONENT_SWIZZLE_A;
        case 0:return VK_COMPONENT_SWIZZLE_ZERO;case 1:return VK_COMPONENT_SWIZZLE_ONE;default:return self;}
}
VkImageView image_sampled_view(GLExec *e,Texture *t){
    Device *d=e->d;
    uint32_t base=std::min(t->base_level,t->levels-1),top=std::min(t->max_level,t->levels-1);if(top<base)top=base;
    VkImageAspectFlags aspect=t->aspect;
    if(t->depth_format||t->stencil_format)aspect=t->ds_mode==GL_STENCIL_INDEX&&t->stencil_format?VK_IMAGE_ASPECT_STENCIL_BIT:(t->depth_format?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_STENCIL_BIT);
    VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};ci.image=root_of(t)->image;ci.viewType=t->view_type;ci.format=t->format;
    ci.components={swz(t->swizzle[0],VK_COMPONENT_SWIZZLE_R),swz(t->swizzle[1],VK_COMPONENT_SWIZZLE_G),swz(t->swizzle[2],VK_COMPONENT_SWIZZLE_B),swz(t->swizzle[3],VK_COMPONENT_SWIZZLE_A)};
    ci.subresourceRange={aspect,t->view_min_level+base,top-base+1,t->view_min_layer,t->layers};
    VkImageViewUsageCreateInfo uci{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};uci.usage=VK_IMAGE_USAGE_SAMPLED_BIT;
    if(!root_of(t)->compressed&&!t->depth_format&&!t->stencil_format)ci.pNext=&uci;
    if(d->fn.CreateImageView(d->device,&ci,nullptr,&t->view)!=VK_SUCCESS){t->view=VK_NULL_HANDLE;gl_note(e,"sampled-view","sampled view refused (format %d)",(int)t->format);}
    else e->stats.image_views++;
    return t->view;
}
/* a texture buffer's texels */
VkBufferView image_texels(GLExec *e,Texture *t,VkBuffer buffer,uint64_t bytes){
    const VkFormat f=vk_format_of(t->internal,nullptr,nullptr,nullptr,nullptr);const uint64_t texel=texel_bytes(f);
    uint64_t range=t->buffer_size?t->buffer_size:bytes-t->buffer_offset;
    range=std::min(range,(uint64_t)e->d->props.limits.maxTexelBufferElements*texel)/texel*texel;
    VkBufferViewCreateInfo vi{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};vi.buffer=buffer;vi.format=f;vi.offset=t->buffer_offset;vi.range=range;
    VkBufferView v;if(e->d->fn.CreateBufferView(e->d->device,&vi,nullptr,&v)!=VK_SUCCESS){gl_note(e,"texel-view","texel buffer view refused");return VK_NULL_HANDLE;}
    return v;
}
/* ---------------------------------------------------------------- samplers */
static VkFilter filt(uint32_t f){return f==GL_NEAREST||f==GL_NEAREST_MIPMAP_NEAREST||f==GL_NEAREST_MIPMAP_LINEAR?VK_FILTER_NEAREST:VK_FILTER_LINEAR;}
static VkSamplerAddressMode wrap(uint32_t w){switch(w){case GL_CLAMP_TO_EDGE:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;case GL_CLAMP_TO_BORDER:return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case GL_MIRRORED_REPEAT:return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;case GL_MIRROR_CLAMP_TO_EDGE:return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;default:return VK_SAMPLER_ADDRESS_MODE_REPEAT;}}
static VkCompareOp cmp(uint32_t f){switch(f){case GL_NEVER:return VK_COMPARE_OP_NEVER;case GL_LESS:return VK_COMPARE_OP_LESS;case GL_EQUAL:return VK_COMPARE_OP_EQUAL;case GL_LEQUAL:return VK_COMPARE_OP_LESS_OR_EQUAL;
    case GL_GREATER:return VK_COMPARE_OP_GREATER;case GL_NOTEQUAL:return VK_COMPARE_OP_NOT_EQUAL;case GL_GEQUAL:return VK_COMPARE_OP_GREATER_OR_EQUAL;default:return VK_COMPARE_OP_ALWAYS;}}
VkSampler image_sampler(GLExec *e,const SamplerState &st,bool integer){
    Device *d=e->d;
    VkSamplerCreateInfo ci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ci.magFilter=filt(st.mag_filter);ci.minFilter=filt(st.min_filter);
    const bool mip=st.min_filter!=GL_NEAREST&&st.min_filter!=GL_LINEAR;
    ci.mipmapMode=st.min_filter==GL_NEAREST_MIPMAP_LINEAR||st.min_filter==GL_LINEAR_MIPMAP_LINEAR?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;
    ci.addressModeU=wrap(st.wrap_s);ci.addressModeV=wrap(st.wrap_t);ci.addressModeW=wrap(st.wrap_r);
    ci.mipLodBias=std::max(-d->props.limits.maxSamplerLodBias,std::min(d->props.limits.maxSamplerLodBias,st.lod_bias));
    if(st.max_aniso>1.0f){ci.anisotropyEnable=VK_TRUE;ci.maxAnisotropy=std::min(st.max_aniso,d->props.limits.maxSamplerAnisotropy);}
    if(st.compare_mode==GL_COMPARE_REF_TO_TEXTURE){ci.compareEnable=VK_TRUE;ci.compareOp=cmp(st.compare_func);}
    /* GL: without a mipmap filter only the base level is used (the minification filter still applies) */
    ci.minLod=mip?std::max(0.0f,st.min_lod):0.0f;ci.maxLod=mip?std::max(ci.minLod,st.max_lod):0.25f;
    VkSamplerCustomBorderColorCreateInfoEXT cb{VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
    if(st.wrap_s==GL_CLAMP_TO_BORDER||st.wrap_t==GL_CLAMP_TO_BORDER||st.wrap_r==GL_CLAMP_TO_BORDER){
        const float *b=st.border;
        if(!b[0]&&!b[1]&&!b[2]&&!b[3])ci.borderColor=integer?VK_BORDER_COLOR_INT_TRANSPARENT_BLACK:VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
        else if(!b[0]&&!b[1]&&!b[2]&&b[3]==1.0f)ci.borderColor=integer?VK_BORDER_COLOR_INT_OPAQUE_BLACK:VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
        else if(b[0]==1.0f&&b[1]==1.0f&&b[2]==1.0f&&b[3]==1.0f)ci.borderColor=integer?VK_BORDER_COLOR_INT_OPAQUE_WHITE:VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        else if(d->has_custom_border){ci.borderColor=VK_BORDER_COLOR_FLOAT_CUSTOM_EXT;memcpy(cb.customBorderColor.float32,b,16);cb.format=VK_FORMAT_UNDEFINED;ci.pNext=&cb;}
        else{gl_note(e,"border","border colour (%g, %g, %g, %g) needs VK_EXT_custom_border_color",b[0],b[1],b[2],b[3]);ci.borderColor=VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;}
    }
    VkSampler s;if(d->fn.CreateSampler(d->device,&ci,nullptr,&s)!=VK_SUCCESS){gl_note(e,"sampler","sampler creation failed");return VK_NULL_HANDLE;}
    e->stats.samplers++;return s;
}
}
