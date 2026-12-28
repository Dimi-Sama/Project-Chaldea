//! `src/core/formats.h`: the pixel, vertex and index formats of the game's own tables, and the portable format of those the
//! renderer has. The order is the game's; a name and a category say how it is stored, not that every device has it.
use super::{Answer, UNAVAILABLE};
use std::ffi::{CStr, c_char};

/// `fgo_observed_format`.
#[repr(C)]
pub struct Observed {
    name: *const c_char,
    category: u32,
    components: u32,
    /// 0: of several widths, or compressed.
    component_bits: u32,
    block: [u32; 2],
    bytes_per_block: u32,
    /// `FGO_FORMAT_*`; 0: known, without a portable one.
    portable: u32,
}
// SAFETY: constant, with names that are constants too.
unsafe impl Sync for Observed {}
/// Name, category, components, bits of one, bytes, portable format.
const fn plain(name: &'static CStr, category: u32, components: u32, component_bits: u32, bytes_per_block: u32, portable: u32) -> Observed {
    Observed { name: name.as_ptr(), category, components, component_bits, block: [1, 1], bytes_per_block, portable }
}
/// Compressed, in blocks of 4 by 4 pixels.
const fn blocks(name: &'static CStr, category: u32, components: u32, bytes_per_block: u32, portable: u32) -> Observed {
    Observed { name: name.as_ptr(), category, components, component_bits: 0, block: [4, 4], bytes_per_block, portable }
}
const UNORM: u32 = 1;
const FLOAT: u32 = 2;
const SINT: u32 = 3;
const UINT: u32 = 4;
const SRGB: u32 = 5;
const DEPTH: u32 = 6;
const DEPTH_STENCIL: u32 = 7;
const INTEGER_TO_FLOAT: u32 = 8;
const SNORM: u32 = 9;
/* OpenGL's depth formats do not say how the processor would store them: 0 bytes, not an invented layout. */
static TEXTURES: [Observed; 37] = [
    plain(c"R8", UNORM, 1, 8, 1, 3),
    plain(c"R3_G3_B2", UNORM, 3, 0, 1, 0),
    plain(c"RGBA4/BGRA_REV", UNORM, 4, 4, 2, 0),
    plain(c"RG8", UNORM, 2, 8, 2, 4),
    plain(c"R16", UNORM, 1, 16, 2, 0),
    plain(c"R16F", FLOAT, 1, 16, 2, 5),
    plain(c"R16I", SINT, 1, 16, 2, 0),
    plain(c"RGBA8", UNORM, 4, 8, 4, 1),
    plain(c"SRGB8_ALPHA8", SRGB, 4, 8, 4, 2),
    plain(c"R32F", FLOAT, 1, 32, 4, 8),
    plain(c"R32UI", UINT, 1, 32, 4, 0),
    plain(c"R32I", SINT, 1, 32, 4, 0),
    plain(c"RG16F", FLOAT, 2, 16, 4, 6),
    plain(c"RG16", UNORM, 2, 16, 4, 0),
    plain(c"RG16I", SINT, 2, 16, 4, 0),
    plain(c"R11F_G11F_B10F", FLOAT, 3, 0, 4, 0),
    plain(c"RGB10_A2/INT_2_10_10_10_REV", UNORM, 4, 0, 4, 0),
    plain(c"RGBA16F", FLOAT, 4, 16, 8, 7),
    plain(c"RG32I", SINT, 2, 32, 8, 0),
    plain(c"RGBA32F", FLOAT, 4, 32, 16, 9),
    blocks(c"RGB_S3TC_DXT1", UNORM, 3, 8, 14),
    blocks(c"SRGB_S3TC_DXT1", SRGB, 3, 8, 0),
    blocks(c"RGBA_S3TC_DXT3", UNORM, 4, 16, 0),
    blocks(c"RGBA_S3TC_DXT5", UNORM, 4, 16, 15),
    blocks(c"SRGB_ALPHA_S3TC_DXT5", SRGB, 4, 16, 0),
    blocks(c"RED_RGTC1", UNORM, 1, 8, 16),
    blocks(c"SIGNED_RED_RGTC1", SNORM, 1, 8, 0),
    blocks(c"RG_RGTC2", UNORM, 2, 16, 17),
    blocks(c"SIGNED_RG_RGTC2", SNORM, 2, 16, 0),
    blocks(c"RGB_BPTC_UNSIGNED_FLOAT", FLOAT, 3, 16, 0),
    blocks(c"RGB_BPTC_SIGNED_FLOAT", FLOAT, 3, 16, 0),
    blocks(c"RGBA_BPTC_UNORM", UNORM, 4, 16, 18),
    blocks(c"SRGB_ALPHA_BPTC_UNORM", SRGB, 4, 16, 0),
    plain(c"DEPTH_COMPONENT24", DEPTH, 1, 24, 0, 10),
    plain(c"DEPTH24_STENCIL8", DEPTH_STENCIL, 2, 0, 0, 11),
    plain(c"DEPTH_COMPONENT32F", DEPTH, 1, 32, 0, 12),
    plain(c"DEPTH32F_STENCIL8", DEPTH_STENCIL, 2, 0, 0, 13),
];
/* Every vertex format of the game is read as floats, whole numbers too. */
static VERTICES: [Observed; 10] = [
    plain(c"U8x2_TO_FLOAT", INTEGER_TO_FLOAT, 2, 8, 2, 0),
    plain(c"U8x4_TO_FLOAT", INTEGER_TO_FLOAT, 4, 8, 4, 0),
    plain(c"U8x4_NORMALIZED", UNORM, 4, 8, 4, 23),
    plain(c"I2_10_10_10_REV_NORMALIZED", SNORM, 4, 0, 4, 0),
    plain(c"U16x2_TO_FLOAT", INTEGER_TO_FLOAT, 2, 16, 4, 0),
    plain(c"U16x4_TO_FLOAT", INTEGER_TO_FLOAT, 4, 16, 8, 0),
    plain(c"F32x1", FLOAT, 1, 32, 4, 19),
    plain(c"F32x2", FLOAT, 2, 32, 8, 20),
    plain(c"F32x3", FLOAT, 3, 32, 12, 21),
    plain(c"F32x4", FLOAT, 4, 32, 16, 22),
];
static INDICES: [Observed; 2] = [plain(c"U16", UINT, 1, 16, 2, 24), plain(c"U32", UINT, 1, 32, 4, 25)];

/// 1 textures, 2 vertices, 3 indices.
pub fn table(table: u32) -> &'static [Observed] {
    match table {
        1 => &TEXTURES,
        2 => &VERTICES,
        3 => &INDICES,
        _ => &[],
    }
}
pub fn portable(table_id: u32, id: u32) -> Answer<u32> {
    table(table_id).get(id as usize).map(|f| f.portable).filter(|&f| f != 0).ok_or(UNAVAILABLE)
}
