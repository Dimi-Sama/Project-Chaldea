/* How the Rust translator translates, as its ffi.rs has it: for vk_glsl_rust.cpp and what else calls it. */
#ifndef FGO_VK_GLSL_RULES_H
#define FGO_VK_GLSL_RULES_H
#include <stdint.h>
extern "C" { struct fgo_glsl_rules { uint8_t emulate_float_atomics, lower_int64, uniform_handles, validate; uint32_t interface_rewrites; }; }
namespace fgovk { fgo_glsl_rules glsl_rules(); /* by the settings of now (vk_glsl.h) */ }
#endif
