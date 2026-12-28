/* vk_glsl.h, vk_spirv_int64.h and vk_spirv_inputs.h over the translator in Rust (src/runtime-rs/src/shaders). The structs are
 * those of its ffi.rs: what a call gives is copied here into the renderer's own types. The C++ versions (vk_glsl.cpp,
 * vk_spirv_int64.cpp, vk_spirv_inputs.cpp) stay for a build without Rust and as the reference of tests/shaders_compare.cpp. */
#include "vk_glsl.h"
#include "vk_glsl_rules.h"
#include "vk_spirv_inputs.h"
#include "vk_spirv_int64.h"
#include <cstddef>

struct fgo_text { const char *data; size_t count; };
template <typename T> struct fgo_list { const T *data; size_t count; const T *begin() const { return data; } const T *end() const { return data + count; } };
extern "C" {
struct fgo_glsl_uniform { fgo_text name; uint32_t offset, base, components, columns, array, array_stride, matrix_stride; int32_t explicit_location; };
struct fgo_glsl_interface { fgo_text name; size_t location_word; uint32_t location, has_location, base, components, locations; };
struct fgo_glsl_descriptor { fgo_text name; uint32_t set, binding, kind, count, size, dim, base; uint8_t arrayed, shadow, multisampled; };
struct fgo_glsl_location { fgo_text name; int32_t location; };
struct fgo_glsl_member { uint32_t of, member, is_signed; };
struct fgo_glsl_module {
    fgo_text log, source;
    fgo_list<uint32_t> words;
    fgo_list<fgo_glsl_uniform> uniforms;
    fgo_list<fgo_glsl_interface> inputs, outputs;
    fgo_list<fgo_glsl_descriptor> descriptors;
    fgo_list<fgo_text> bindless;
    fgo_list<fgo_glsl_location> locations;
    fgo_list<fgo_glsl_member> int64_members;
    uint32_t loose_size, fragment_outputs, interface_rewrites, local_size[3];
    uint8_t ok, uses_draw_id, writes_clip_distance, uses_pointers, int64_lowered;
};
struct fgo_spirv_opcode { uint32_t op, count; };
struct fgo_spirv_result {
    fgo_list<uint32_t> words;
    fgo_text log;
    fgo_list<fgo_glsl_member> int64_members;
    fgo_list<fgo_spirv_opcode> opcodes;
    uint32_t count;
    uint8_t ok, changed;
};
typedef void (*fgo_show_module)(void *to, const fgo_glsl_module *module);
typedef void (*fgo_show_result)(void *to, const fgo_spirv_result *result);
void fgo_glsl_compile(uint32_t stage, fgo_text source, fgo_glsl_rules rules, void *to, fgo_show_module show);
void fgo_glsl_translate(uint32_t stage, fgo_text source, fgo_glsl_rules rules, void *to, fgo_show_module show);
void fgo_glsl_join(fgo_list<fgo_glsl_interface> outputs, fgo_glsl_interface *inputs, size_t count);
void fgo_glsl_cache_directory(fgo_text directory);
void fgo_glsl_cache_counts(uint64_t *hits, uint64_t *misses);
uint32_t fgo_glsl_interface_setting(void);
int fgo_glsl_uniform_handles_setting(void);
void fgo_spirv_pass(uint32_t pass, fgo_list<uint32_t> words, uint32_t unsigned_mask, uint32_t signed_mask, void *to, fgo_show_result show);
int fgo_spirv_free_of_int64(fgo_list<uint32_t> words);
}

namespace fgovk {
bool glsl_validation = false;
bool glsl_emulate_float_atomics = false;
bool glsl_lower_int64 = false;
int glsl_uniform_handles = -1;
int glsl_shader_opt = -1;

static fgo_text text(const std::string &s) { return {s.data(), s.size()}; }
static std::string string(const fgo_text &t) { return std::string(t.data, t.count); }
static fgo_glsl_rules rules(uint32_t allowed) {
    if (glsl_uniform_handles < 0) glsl_uniform_handles = fgo_glsl_uniform_handles_setting();
    return {glsl_emulate_float_atomics, glsl_lower_int64, glsl_uniform_handles == 1, glsl_validation, allowed};
}
static std::vector<InterfaceVar> interface_of(const fgo_list<fgo_glsl_interface> &list) {
    std::vector<InterfaceVar> out;
    for (const fgo_glsl_interface &v : list) {
        InterfaceVar o;
        o.name = string(v.name); o.location = v.location; o.location_word = v.location_word; o.has_location = v.has_location != 0;
        o.base = v.base; o.components = v.components; o.locations = v.locations;
        out.push_back(std::move(o));
    }
    return out;
}
/* what a translation says, without its text and log */
static void flags_of(const fgo_glsl_module &m, StageModule &out) {
    out.uses_draw_id = m.uses_draw_id != 0; out.writes_clip_distance = m.writes_clip_distance != 0; out.uses_pointers = m.uses_pointers != 0;
    out.uses_bindless = m.bindless.count != 0; out.shader_opt = m.interface_rewrites;
    for (const fgo_text &t : m.bindless) out.bindless_types.push_back(string(t));
    for (const fgo_glsl_location &l : m.locations) out.explicit_locations.push_back({string(l.name), l.location});
}
static void copy_module(void *to, const fgo_glsl_module *p) {
    StageModule &out = *static_cast<StageModule *>(to);
    const fgo_glsl_module &m = *p;
    flags_of(m, out);
    out.ok = m.ok != 0; out.log = string(m.log); out.vulkan_source = string(m.source);
    out.spirv.assign(m.words.begin(), m.words.end());
    for (const fgo_glsl_descriptor &d : m.descriptors) {
        DescriptorInfo o;
        o.set = d.set; o.binding = d.binding; o.kind = d.kind; o.count = d.count; o.name = string(d.name); o.size = d.size;
        o.dim = d.dim; o.arrayed = d.arrayed != 0; o.shadow = d.shadow != 0; o.multisampled = d.multisampled != 0; o.base = d.base;
        out.descriptors.push_back(std::move(o));
    }
    out.default_block_size = m.loose_size;
    for (const fgo_glsl_uniform &u : m.uniforms) {
        UniformInfo o;
        o.name = string(u.name); o.offset = u.offset; o.base = u.base; o.components = u.components; o.columns = u.columns;
        o.array = u.array; o.array_stride = u.array_stride; o.matrix_stride = u.matrix_stride; o.explicit_location = u.explicit_location;
        out.uniforms.push_back(std::move(o));
    }
    out.inputs = interface_of(m.inputs); out.outputs = interface_of(m.outputs);
    out.fragment_outputs = m.fragment_outputs;
    for (int k = 0; k < 3; ++k) out.local_size[k] = m.local_size[k] ? m.local_size[k] : 1;
    out.int64_lowered = m.int64_lowered != 0;
    for (const fgo_glsl_member &i : m.int64_members) out.int64_members[{i.of, i.member}] = i.is_signed != 0;
}

void glsl_set_cache_dir(const std::string &dir) { fgo_glsl_cache_directory(text(dir)); }
void glsl_cache_stats(uint64_t *hits, uint64_t *misses) { fgo_glsl_cache_counts(hits, misses); }
uint32_t glsl_shader_opt_mask() {
    if (glsl_shader_opt < 0) glsl_shader_opt = (int)fgo_glsl_interface_setting();
    return (uint32_t)glsl_shader_opt;
}
fgo_glsl_rules glsl_rules() { return rules(glsl_shader_opt_mask()); }
bool glsl_compile(Stage stage, const std::string &source, StageModule &out) { return glsl_compile_opt(stage, source, out, glsl_shader_opt_mask()); }
bool glsl_compile_opt(Stage stage, const std::string &source, StageModule &out, uint32_t allowed) {
    const std::string kept = source; /* the caller's source may be part of what is written */
    out = StageModule();
    out.stage = stage;
    fgo_glsl_compile(stage, text(kept), rules(allowed), &out, copy_module);
    return out.ok;
}
bool glsl_translate(Stage stage, const std::string &source, std::string &vulkan_source, std::string &log, StageModule *flags) {
    struct Out { std::string &source, &log; StageModule *flags; bool ok; } out{vulkan_source, log, flags, false};
    fgo_glsl_translate(stage, text(source), rules(0), &out, [](void *to, const fgo_glsl_module *m) {
        Out &o = *static_cast<Out *>(to);
        o.ok = m->ok != 0; o.log += string(m->log);
        if (o.ok) o.source = string(m->source);
        if (o.flags) flags_of(*m, *o.flags);
    });
    return out.ok;
}
bool glsl_link(std::vector<StageModule *> &stages, std::string &log) {
    const auto list = [](const std::vector<InterfaceVar> &in) {
        std::vector<fgo_glsl_interface> out;
        for (const InterfaceVar &v : in) out.push_back({text(v.name), v.location_word, v.location, v.has_location, v.base, v.components, v.locations});
        return out;
    };
    for (size_t i = 1; i < stages.size(); ++i) {
        StageModule *from = stages[i - 1], *to = stages[i];
        if (!from || !to) continue;
        const auto outputs = list(from->outputs);
        auto inputs = list(to->inputs);
        fgo_glsl_join({outputs.data(), outputs.size()}, inputs.data(), inputs.size());
        for (size_t k = 0; k < inputs.size(); ++k) {
            InterfaceVar &in = to->inputs[k];
            if (!in.has_location || !in.location_word) continue;
            if (in.location_word >= to->spirv.size()) { log += "interface patch outside module\n"; return false; }
            to->spirv[in.location_word] = in.location = inputs[k].location;
        }
    }
    return true;
}

/* ---- the passes on their own */
namespace {
struct Pass { std::vector<uint32_t> *words; std::string *log; Int64Lowering *info; unsigned count; bool ok; };
bool run_pass(uint32_t pass, const std::vector<uint32_t> &in, uint32_t unsigned_mask, uint32_t signed_mask, Pass &out) {
    fgo_spirv_pass(pass, {in.data(), in.size()}, unsigned_mask, signed_mask, &out, [](void *to, const fgo_spirv_result *r) {
        Pass &o = *static_cast<Pass *>(to);
        o.ok = r->ok != 0; o.count = r->count; *o.log += string(r->log);
        if (o.ok) o.words->assign(r->words.begin(), r->words.end());
        if (!o.info) return;
        o.info->lowered = r->count; o.info->changed = r->changed != 0;
        for (const fgo_glsl_member &m : r->int64_members) o.info->int64_members[{m.of, m.member}] = m.is_signed != 0;
        for (const fgo_spirv_opcode &c : r->opcodes) o.info->opcodes[c.op] = c.count;
    });
    return out.ok;
}
}
bool spirv_lower_int64(std::vector<uint32_t> &spirv, Int64Lowering &info, std::string &log) {
    Pass p{&spirv, &log, &info, 0, false};
    return run_pass(0, spirv, 0, 0, p);
}
bool spirv_split_buffer_composite_stores(std::vector<uint32_t> &spirv, unsigned &split, std::string &log) {
    Pass p{&spirv, &log, nullptr, 0, false};
    const bool ok = run_pass(1, spirv, 0, 0, p);
    split = p.count;
    return ok;
}
bool spirv_expand_copy_logical(std::vector<uint32_t> &spirv, unsigned &expanded, std::string &log) {
    Pass p{&spirv, &log, nullptr, 0, false};
    const bool ok = run_pass(2, spirv, 0, 0, p);
    expanded = p.count;
    return ok;
}
bool spirv_vertex_inputs_to_int(const std::vector<uint32_t> &in, uint32_t unsigned_mask, uint32_t signed_mask, std::vector<uint32_t> &out, std::string &log) {
    Pass p{&out, &log, nullptr, 0, false};
    return run_pass(3, in, unsigned_mask, signed_mask, p);
}
bool spirv_free_of_int64(const std::vector<uint32_t> &spirv) { return fgo_spirv_free_of_int64({spirv.data(), spirv.size()}) != 0; }
} // namespace fgovk
