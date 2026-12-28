#include "formats.h"
/* Table RVAs 14B60F0 / 14B66F0 / 14A9BC0.
   Names/categories preserve the stored representation, not upload correctness.
   component_bits == 0 denotes mixed packed widths or block compression.
   bytes_per_block includes both components of depth/stencil formats. */
#define T(n,k,c,b,z,p) {n,k,c,b,1,1,z,p}
#define B(n,k,c,z,p) {n,k,c,0,4,4,z,p}
static const fgo_observed_format textures[] = {
 T("R8",FGO_OBS_UNORM,1,8,1,FGO_FORMAT_R8_UNORM),
 T("R3_G3_B2",FGO_OBS_UNORM,3,0,1,0),
 T("RGBA4/BGRA_REV",FGO_OBS_UNORM,4,4,2,0),
 T("RG8",FGO_OBS_UNORM,2,8,2,FGO_FORMAT_RG8_UNORM),
 T("R16",FGO_OBS_UNORM,1,16,2,0),
 T("R16F",FGO_OBS_FLOAT,1,16,2,FGO_FORMAT_R16_FLOAT),
 T("R16I",FGO_OBS_SINT,1,16,2,0),
 T("RGBA8",FGO_OBS_UNORM,4,8,4,FGO_FORMAT_RGBA8_UNORM),
 T("SRGB8_ALPHA8",FGO_OBS_SRGB,4,8,4,FGO_FORMAT_RGBA8_SRGB),
 T("R32F",FGO_OBS_FLOAT,1,32,4,FGO_FORMAT_R32_FLOAT),
 T("R32UI",FGO_OBS_UINT,1,32,4,0),
 T("R32I",FGO_OBS_SINT,1,32,4,0),
 T("RG16F",FGO_OBS_FLOAT,2,16,4,FGO_FORMAT_RG16_FLOAT),
 T("RG16",FGO_OBS_UNORM,2,16,4,0),
 T("RG16I",FGO_OBS_SINT,2,16,4,0),
 T("R11F_G11F_B10F",FGO_OBS_FLOAT,3,0,4,0),
 T("RGB10_A2/INT_2_10_10_10_REV",FGO_OBS_UNORM,4,0,4,0),
 T("RGBA16F",FGO_OBS_FLOAT,4,16,8,FGO_FORMAT_RGBA16_FLOAT),
 T("RG32I",FGO_OBS_SINT,2,32,8,0),
 T("RGBA32F",FGO_OBS_FLOAT,4,32,16,FGO_FORMAT_RGBA32_FLOAT),
 B("RGB_S3TC_DXT1",FGO_OBS_UNORM,3,8,FGO_FORMAT_BC1_RGB),
 B("SRGB_S3TC_DXT1",FGO_OBS_SRGB,3,8,0),
 B("RGBA_S3TC_DXT3",FGO_OBS_UNORM,4,16,0),
 B("RGBA_S3TC_DXT5",FGO_OBS_UNORM,4,16,FGO_FORMAT_BC3_RGBA),
 B("SRGB_ALPHA_S3TC_DXT5",FGO_OBS_SRGB,4,16,0),
 B("RED_RGTC1",FGO_OBS_UNORM,1,8,FGO_FORMAT_BC4_UNORM),
 B("SIGNED_RED_RGTC1",FGO_OBS_SNORM,1,8,0),
 B("RG_RGTC2",FGO_OBS_UNORM,2,16,FGO_FORMAT_BC5_UNORM),
 B("SIGNED_RG_RGTC2",FGO_OBS_SNORM,2,16,0),
 B("RGB_BPTC_UNSIGNED_FLOAT",FGO_OBS_FLOAT,3,16,0),
 B("RGB_BPTC_SIGNED_FLOAT",FGO_OBS_FLOAT,3,16,0),
 B("RGBA_BPTC_UNORM",FGO_OBS_UNORM,4,16,FGO_FORMAT_BC7_RGBA),
 B("SRGB_ALPHA_BPTC_UNORM",FGO_OBS_SRGB,4,16,0),
 /* GL depth internal formats do not determine CPU packing/storage width.
    Leave bytes_per_block 0 rather than invent a D24 memory layout. */
 T("DEPTH_COMPONENT24",FGO_OBS_DEPTH,1,24,0,FGO_FORMAT_D24_UNORM),
 T("DEPTH24_STENCIL8",FGO_OBS_DEPTH_STENCIL,2,0,0,FGO_FORMAT_D24S8),
 T("DEPTH_COMPONENT32F",FGO_OBS_DEPTH,1,32,0,FGO_FORMAT_D32_FLOAT),
 T("DEPTH32F_STENCIL8",FGO_OBS_DEPTH_STENCIL,2,0,0,FGO_FORMAT_D32S8)
};
/* Every original vertex entry uses glVertexArrayAttribFormat: unnormalized
   integer input converts to float, never an integer shader-input contract. */
static const fgo_observed_format vertices[] = {
 T("U8x2_TO_FLOAT",FGO_OBS_INTEGER_TO_FLOAT,2,8,2,0),
 T("U8x4_TO_FLOAT",FGO_OBS_INTEGER_TO_FLOAT,4,8,4,0),
 T("U8x4_NORMALIZED",FGO_OBS_UNORM,4,8,4,FGO_FORMAT_U8_4_NORM),
 T("I2_10_10_10_REV_NORMALIZED",FGO_OBS_SNORM,4,0,4,0),
 T("U16x2_TO_FLOAT",FGO_OBS_INTEGER_TO_FLOAT,2,16,4,0),
 T("U16x4_TO_FLOAT",FGO_OBS_INTEGER_TO_FLOAT,4,16,8,0),
 T("F32x1",FGO_OBS_FLOAT,1,32,4,FGO_FORMAT_F32_1),
 T("F32x2",FGO_OBS_FLOAT,2,32,8,FGO_FORMAT_F32_2),
 T("F32x3",FGO_OBS_FLOAT,3,32,12,FGO_FORMAT_F32_3),
 T("F32x4",FGO_OBS_FLOAT,4,32,16,FGO_FORMAT_F32_4)
};
static const fgo_observed_format indices[] = {
 T("U16",FGO_OBS_UINT,1,16,2,FGO_FORMAT_INDEX_U16),
 T("U32",FGO_OBS_UINT,1,32,4,FGO_FORMAT_INDEX_U32)
};
#undef T
#undef B
uint32_t fgo_observed_format_count(uint32_t table)
{
    switch(table) {
    case FGO_OBS_TEXTURE: return (uint32_t)(sizeof(textures)/sizeof(*textures));
    case FGO_OBS_VERTEX: return (uint32_t)(sizeof(vertices)/sizeof(*vertices));
    case FGO_OBS_INDEX: return (uint32_t)(sizeof(indices)/sizeof(*indices));
    default: return 0;
    }
}
const fgo_observed_format *fgo_observed_format_info(uint32_t table,uint32_t id)
{
    if(id>=fgo_observed_format_count(table)) return 0;
    switch(table) {
    case FGO_OBS_TEXTURE: return &textures[id];
    case FGO_OBS_VERTEX: return &vertices[id];
    case FGO_OBS_INDEX: return &indices[id];
    default: return 0;
    }
}
fgo_status fgo_map_observed_format(uint32_t table,uint32_t id,uint32_t *portable)
{
    const fgo_observed_format *entry=fgo_observed_format_info(table,id);
    if(!portable) return FGO_INVALID;
    if(!entry || !entry->portable_format) return FGO_UNAVAILABLE;
    *portable=entry->portable_format;
    return FGO_OK;
}
