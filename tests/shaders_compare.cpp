/* The shader translator in Rust (src/runtime-rs/src/shaders) against the C++ one (vk_glsl.cpp and the SPIR-V passes, compiled
 * in the namespace fgovk_cxx): the same shaders under every option, and everything each one gives must be equal: the text,
 * the module word for word, the reflection, the log and what is refused and why.
 *
 *   shaders_compare                 owned shaders, and tens of thousands of damaged forms of them (translation only)
 *   shaders_compare <directory>     the <stage>_<hash>.glsl files a run of the game recorded (private: only numbers are shown)
 *   shaders_compare <directory> time <empty directory>     what each step costs, on one thread and on several */
#include "vk_glsl.h"
#include "vk_spirv_inputs.h"
#include "vk_spirv_int64.h"
#undef FGO_VK_GLSL_H
#undef FGO_VK_SPIRV_INPUTS_H
#undef FGO_VK_SPIRV_INT64_H
#define fgovk fgovk_cxx
#include "vk_glsl.h"
#include "vk_spirv_inputs.h"
#include "vk_spirv_int64.h"
#undef fgovk
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
namespace rs = fgovk;
namespace cx = fgovk_cxx;
namespace fs = std::filesystem;

static std::atomic<unsigned> texts, refused_texts, modules, refused_modules, words_compared, lowered, converted, split, expanded, pointers, rewritten, differences;
static std::mutex report;
static void differ(const std::string &name, const char *mode, const char *what, const std::string &a = "", const std::string &b = "") {
    if (++differences > 12) return;
    std::lock_guard<std::mutex> lock(report);
    size_t k = 0;
    while (k < a.size() && k < b.size() && a[k] == b[k]) ++k;
    const size_t from = k > 60 ? k - 60 : 0;
    printf("DIFFERENT %s [%s]: %s\n", name.c_str(), mode, what);
    if (a != b) printf("  C++  ...%s\n  Rust ...%s\n", a.substr(from, 160).c_str(), b.substr(from, 160).c_str());
}

/* everything a compiled stage says, as one text */
template <class M> static std::string described(const M &m) {
    std::ostringstream o;
    o << "ok " << m.ok << " draw " << m.uses_draw_id << " clip " << m.writes_clip_distance << " pointers " << m.uses_pointers << " bindless " << m.uses_bindless
      << " outputs " << m.fragment_outputs << " local " << m.local_size[0] << ' ' << m.local_size[1] << ' ' << m.local_size[2] << " rewrites " << m.shader_opt
      << " lowered " << m.int64_lowered << " block " << m.default_block_size << '\n';
    for (auto &b : m.bindless_types) o << "bindless " << b << '\n';
    for (auto &l : m.explicit_locations) o << "location " << l.first << ' ' << l.second << '\n';
    for (auto &i : m.int64_members) o << "int64 " << i.first.first << ' ' << i.first.second << ' ' << i.second << '\n';
    for (auto &d : m.descriptors)
        o << "descriptor " << d.name << ' ' << d.set << ' ' << d.binding << ' ' << d.kind << ' ' << d.count << ' ' << d.size << ' ' << d.dim << ' ' << d.arrayed << d.shadow
          << d.multisampled << ' ' << d.base << '\n';
    for (auto &u : m.uniforms)
        o << "uniform " << u.name << ' ' << u.offset << ' ' << u.base << ' ' << u.components << ' ' << u.columns << ' ' << u.array << ' ' << u.array_stride << ' '
          << u.matrix_stride << ' ' << u.explicit_location << '\n';
    for (auto *list : {&m.inputs, &m.outputs})
        for (auto &v : *list)
            o << (list == &m.inputs ? "in " : "out ") << v.name << ' ' << v.location << ' ' << v.location_word << ' ' << v.has_location << ' ' << v.base << ' ' << v.components
              << ' ' << v.locations << '\n';
    return o.str();
}

struct Mode { const char *name; bool atomics, int64, handles, validate; uint32_t rewrites; };
static const Mode MODES[] = {
    {"plain", false, false, false, false, 0},
    {"no float atomics, uniform handles", true, false, true, false, 0},
    {"no 64-bit integers", false, true, false, false, 0},
    {"interface rewrites", false, false, false, false, 1 | 2 | 4 | 32},
    {"interface rewrites shown", false, false, false, false, 1 | 2 | 16 | 32},
};
static void set_mode(const Mode &m) {
    rs::glsl_emulate_float_atomics = cx::glsl_emulate_float_atomics = m.atomics;
    rs::glsl_lower_int64 = cx::glsl_lower_int64 = m.int64;
    rs::glsl_uniform_handles = cx::glsl_uniform_handles = m.handles;
    rs::glsl_validation = cx::glsl_validation = m.validate;
}

struct Shader { std::string name; int stage; std::string source; };
static void compare_text(const Shader &s, const char *mode) {
    std::string a, b, la, lb;
    cx::StageModule fa; rs::StageModule fb;
    const bool oa = cx::glsl_translate((cx::Stage)s.stage, s.source, a, la, &fa), ob = rs::glsl_translate((rs::Stage)s.stage, s.source, b, lb, &fb);
    ++texts; refused_texts += !oa;
    if (oa != ob || la != lb) differ(s.name, mode, "translation log", la, lb);
    if (oa && ob && a != b) differ(s.name, mode, "translated text", a, b);
    if (oa && ob && described(fa) != described(fb)) differ(s.name, mode, "translation flags", described(fa), described(fb));
    pointers += oa && fa.uses_pointers;
}
template <class F, class G> static bool compare_pass(const std::string &name, const char *what, const std::vector<uint32_t> &in, std::vector<uint32_t> &out, F cxx, G rust) {
    std::vector<uint32_t> a = in, b = in; std::string la, lb, ia, ib;
    const bool oa = cxx(a, la, ia), ob = rust(b, lb, ib);
    if (oa != ob || la != lb) differ(name, what, "log of a pass", la, lb);
    else if (oa && (a != b || ia != ib)) differ(name, what, a != b ? "module after a pass" : "report of a pass", ia, ib);
    out = a;
    return oa && a != in;
}
template <class I> static std::string info_text(const I &i) {
    std::ostringstream o;
    o << i.changed << ' ' << i.lowered;
    for (auto &m : i.int64_members) o << " m" << m.first.first << '.' << m.first.second << '=' << m.second;
    for (auto &c : i.opcodes) o << " o" << c.first << 'x' << c.second;
    return o.str();
}
static void compare_passes(const Shader &s, const std::vector<uint32_t> &module, uint32_t locations) {
    std::vector<uint32_t> out;
    typedef std::vector<uint32_t> W; typedef std::string S;
    lowered += compare_pass(s.name, "int64", module, out,
        [](W &w, S &l, S &i) { cx::Int64Lowering x; const bool ok = cx::spirv_lower_int64(w, x, l); i = info_text(x); return ok; },
        [](W &w, S &l, S &i) { rs::Int64Lowering x; const bool ok = rs::spirv_lower_int64(w, x, l); i = info_text(x); return ok; });
    if (cx::spirv_free_of_int64(module) != rs::spirv_free_of_int64(module) || cx::spirv_free_of_int64(out) != rs::spirv_free_of_int64(out)) differ(s.name, "int64", "free of");
    W next;
    split += compare_pass(s.name, "split", module, next,
        [](W &w, S &l, S &i) { unsigned n; const bool ok = cx::spirv_split_buffer_composite_stores(w, n, l); i = std::to_string(n); return ok; },
        [](W &w, S &l, S &i) { unsigned n; const bool ok = rs::spirv_split_buffer_composite_stores(w, n, l); i = std::to_string(n); return ok; });
    expanded += compare_pass(s.name, "copies", module, next,
        [](W &w, S &l, S &i) { unsigned n; const bool ok = cx::spirv_expand_copy_logical(w, n, l); i = std::to_string(n); return ok; },
        [](W &w, S &l, S &i) { unsigned n; const bool ok = rs::spirv_expand_copy_logical(w, n, l); i = std::to_string(n); return ok; });
    if (s.stage != 0) return;
    /* all of them, each one, and some that are refused */
    for (int k = -3; k < 16; ++k) {
        const uint32_t some = k == -1 ? locations : k == -2 ? locations & 0x5555u : k == -3 ? locations & 0xaaaau : locations & (1u << k), other = k == -2 ? locations & 0xaaaau : k == 9 ? 2u : 0u;
        if (!some) continue;
        for (int sign = 0; sign < 2; ++sign)
            converted += compare_pass(s.name, "inputs", module, next,
                [&](W &w, S &l, S &) { W o; const bool ok = cx::spirv_vertex_inputs_to_int(w, sign ? other : some, sign ? some : other, o, l); if (ok) w = o; return ok; },
                [&](W &w, S &l, S &) { W o; const bool ok = rs::spirv_vertex_inputs_to_int(w, sign ? other : some, sign ? some : other, o, l); if (ok) w = o; return ok; });
    }
}
static void compare_module(const Shader &s, const Mode &mode, bool passes) {
    cx::StageModule a; rs::StageModule b;
    cx::glsl_compile_opt((cx::Stage)s.stage, s.source, a, mode.rewrites); rs::glsl_compile_opt((rs::Stage)s.stage, s.source, b, mode.rewrites);
    ++modules; refused_modules += !a.ok; rewritten += a.shader_opt != 0;
    if (a.ok != b.ok || a.log != b.log) return differ(s.name, mode.name, "log", a.log, b.log);
    if (a.vulkan_source != b.vulkan_source) return differ(s.name, mode.name, "text", a.vulkan_source, b.vulkan_source);
    if (!a.ok) { if (&mode == MODES && getenv("SHADERS_COMPARE_REFUSED")) printf("refused %s: %s\n", s.name.c_str(), a.log.c_str()); return; }
    words_compared += (unsigned)a.spirv.size();
    if (a.spirv != b.spirv) differ(s.name, mode.name, "module");
    const std::string da = described(a), db = described(b);
    if (da != db) differ(s.name, mode.name, "reflection", da, db);
    if (!passes) return;
    uint32_t locations = 0;
    for (auto &i : a.inputs) for (uint32_t k = 0; i.has_location && k < i.locations && i.location + k < 32; ++k) locations |= 1u << (i.location + k);
    compare_passes(s, a.spirv, locations);
}
/* consecutive stages joined by name; also stages that do not belong together */
static void compare_links(const std::vector<Shader> &all) {
    std::vector<cx::StageModule> a(all.size()); std::vector<rs::StageModule> b(all.size());
    for (size_t k = 0; k < all.size(); ++k) { cx::glsl_compile_opt((cx::Stage)all[k].stage, all[k].source, a[k], 0); rs::glsl_compile_opt((rs::Stage)all[k].stage, all[k].source, b[k], 0); }
    for (size_t i = 0; i < all.size(); ++i)
        for (size_t j = 0; j < all.size(); ++j) {
            if (!a[i].ok || !a[j].ok || all[i].stage >= all[j].stage || all[j].stage == 5) continue;
            cx::StageModule p = a[i], c = a[j]; rs::StageModule q = b[i], d = b[j];
            std::vector<cx::StageModule *> x{&p, nullptr, &c, &c}; std::vector<rs::StageModule *> y{&q, nullptr, &d, &d};
            x.erase(x.begin() + 1); y.erase(y.begin() + 1); x.pop_back(); y.pop_back();
            std::string la, lb;
            if (cx::glsl_link(x, la) != rs::glsl_link(y, lb) || la != lb || c.spirv != d.spirv || described(c) != described(d)) differ(all[i].name + "+" + all[j].name, "link", "joined stages");
        }
}

template <class F> static void parallel(size_t count, F f) {
    const unsigned n = std::max(1u, std::min(12u, std::thread::hardware_concurrency() / 2));
    std::atomic<size_t> next{0};
    std::vector<std::thread> threads;
    for (unsigned t = 0; t < n; ++t) threads.emplace_back([&] { for (size_t k; (k = next++) < count;) f(k); });
    for (auto &t : threads) t.join();
}

#include "shaders_compare_sources.h"

/* a shader with a few of its parts removed, doubled, exchanged or replaced */
static std::string damaged(const std::string &source, std::mt19937 &random) {
    std::vector<std::string> parts;
    for (size_t k = 0; k < source.size();) {
        size_t e = k + 1;
        if (isalnum((unsigned char)source[k]) || source[k] == '_') while (e < source.size() && (isalnum((unsigned char)source[e]) || source[e] == '_')) ++e;
        parts.push_back(source.substr(k, e - k)); k = e;
    }
    static const char *const OTHER[] = {"*", "(", ")", "[", "]", "{", "}", ";", ",", ".", "->", "++", "--", "+", "-", "=", "+=", "?", ":", "&", "float", "const ", "uint64_t ", "struct ", "in ",
        "out ", "uniform ", "atomicAdd", "packPtr", "0", "(2)", "1e+3", "0x1F", " ", "\n", "/* */", "//", "\n#else\n", "\n#endif\n", "\n#if 1\n", "sampler2D", "gl_InstanceID", "layout(location = (3)) ",
        "highp ", "min3", "texture2D", "== ", "/ 0", "return ", "p", "f", "recs"};
    const unsigned count = 1 + random() % 3;
    for (unsigned k = 0; k < count && !parts.empty(); ++k) {
        const size_t at = random() % parts.size();
        switch (random() % 5) {
        case 0: parts.erase(parts.begin() + (long)at); break;
        case 1: { const std::string p = parts[at]; parts.insert(parts.begin() + (long)at, p); break; }
        case 2: std::swap(parts[at], parts[random() % parts.size()]); break;
        case 3: parts[at] = parts[random() % parts.size()]; break;
        default: parts[at] = OTHER[random() % (sizeof OTHER / sizeof *OTHER)]; break;
        }
    }
    std::string out;
    for (auto &p : parts) out += p;
    return out;
}

/* milliseconds for all the shaders; the versions take turns, and the least of the rounds counts */
template <class F> static double timed(F f) {
    const auto from = std::chrono::steady_clock::now(); f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}
static void time_steps(const std::vector<Shader> &all, const char *cache) {
    enum { TEXT, MODULE, THREADS, LOADED, STEPS };
    static const char *const STEP[] = {"text only, 1 thread", "text + glslang, 1 thread", "text + glslang, threads", "from the cache, 1 thread"};
    double least[STEPS][2];
    for (auto &l : least) l[0] = l[1] = 1e30;
    const auto keep = [&](int step, int rust, double ms) { least[step][rust] = std::min(least[step][rust], ms); };
    set_mode(MODES[0]);
    for (int round = 0; round < 3; ++round) {
        cx::glsl_set_cache_dir(""); rs::glsl_set_cache_dir("");
        std::string out, log;
        keep(TEXT, 0, timed([&] { for (auto &s : all) { cx::StageModule m; cx::glsl_translate((cx::Stage)s.stage, s.source, out, log, &m); } }));
        keep(TEXT, 1, timed([&] { for (auto &s : all) { rs::StageModule m; rs::glsl_translate((rs::Stage)s.stage, s.source, out, log, &m); } }));
        const auto cxx = [&](size_t k) { cx::StageModule m; cx::glsl_compile_opt((cx::Stage)all[k].stage, all[k].source, m, 0); };
        const auto rust = [&](size_t k) { rs::StageModule m; rs::glsl_compile_opt((rs::Stage)all[k].stage, all[k].source, m, 0); };
        keep(MODULE, 0, timed([&] { for (size_t k = 0; k < all.size(); ++k) cxx(k); }));
        keep(MODULE, 1, timed([&] { for (size_t k = 0; k < all.size(); ++k) rust(k); }));
        keep(THREADS, 0, timed([&] { parallel(all.size(), cxx); }));
        keep(THREADS, 1, timed([&] { parallel(all.size(), rust); }));
        const std::string dir = cache;
        cx::glsl_set_cache_dir(dir + "/cxx"); rs::glsl_set_cache_dir(dir + "/rust");
        if (!round) { parallel(all.size(), cxx); parallel(all.size(), rust); }
        keep(LOADED, 0, timed([&] { for (size_t k = 0; k < all.size(); ++k) cxx(k); }));
        keep(LOADED, 1, timed([&] { for (size_t k = 0; k < all.size(); ++k) rust(k); }));
    }
    printf("%zu shaders, milliseconds in all (one shader)\n", all.size());
    for (int k = 0; k < STEPS; ++k)
        printf("  %-26s C++ %9.1f (%.3f)   Rust %9.1f (%.3f)\n", STEP[k], least[k][0], least[k][0] / (double)all.size(), least[k][1], least[k][1] / (double)all.size());
}

int main(int argc, char **argv) {
    std::vector<Shader> shaders;
    const bool game = argc > 1;
    if (game) {
        const std::pair<const char *, int> STAGES[] = {{"8b31", 0}, {"8e88", 1}, {"8e87", 2}, {"8dd9", 3}, {"8b30", 4}, {"91b9", 5}};
        for (auto &f : fs::directory_iterator(argv[1])) {
            const std::string name = f.path().filename().string();
            for (auto &s : STAGES) if (f.path().extension() == ".glsl" && !name.compare(0, 4, s.first)) {
                std::ifstream in(f.path(), std::ios::binary);
                shaders.push_back({name, s.second, std::string(std::istreambuf_iterator<char>(in), {})});
            }
        }
    } else {
        for (auto &s : OWNED) shaders.push_back({s.name, s.stage, s.source});
        shaders.push_back({"NUL at the end", 4, std::string(OWNED[2].source) + '\0' + "}"});
        shaders.push_back({"comment in another encoding", 4, "/* \x83\x5c\xe3 */ // \x82\xa0\n" + std::string(OWNED[1].source)});
    }
    if (argc == 4 && !strcmp(argv[2], "time")) { /* one in eight */
        std::vector<Shader> some;
        for (size_t k = 0; k < shaders.size(); k += 8) some.push_back(shaders[k]);
        time_steps(some, argv[3]); return 0; }
    for (const Mode &mode : MODES) {
        fprintf(stderr, "%s\n", mode.name);
        set_mode(mode);
        parallel(shaders.size(), [&](size_t k) { if (!mode.rewrites) compare_text(shaders[k], mode.name); compare_module(shaders[k], mode, &mode == MODES); });
    }
    if (!game) {
        fprintf(stderr, "links, validation, damaged shaders\n");
        set_mode(MODES[0]);
        compare_links(shaders);
        Mode checked{"validated", false, true, false, true, 0};
        set_mode(checked);
        for (auto &s : shaders) compare_module(s, checked, false);
        for (int k = 0; k < 2; ++k) {
            set_mode(MODES[k]);
            const size_t count = argc == 1 ? 20000 : 0;
            parallel(count, [&](size_t n) {
                std::mt19937 random((unsigned)n * 2 + (unsigned)k);
                /* not the last one: bytes of another encoding outside a comment are refused by both, in other words */
                const Shader &s = shaders[random() % (shaders.size() - 1)];
                compare_text({s.name + " #" + std::to_string(n), s.stage, damaged(s.source, random)}, MODES[k].name);
            });
        }
    }
    printf("%zu shaders: %u texts (%u refused, %u with pointers), %u modules (%u refused, %u rewritten), %u words\n", shaders.size(), texts.load(), refused_texts.load(),
           pointers.load(), modules.load(), refused_modules.load(), rewritten.load(), words_compared.load());
    printf("passes that changed a module: %u int64, %u inputs, %u split, %u copies\n", lowered.load(), converted.load(), split.load(), expanded.load());
    bool enough = texts && modules && lowered && converted && pointers && rewritten;
    if (!game) enough = enough && refused_texts > 1000 && texts - refused_texts > 5000 && split && expanded && refused_modules;
    if (!enough) printf("not enough was compared\n");
    printf("%s: %u differences\n", differences || !enough ? "FAIL" : "PASS", differences.load());
    return differences || !enough;
}
