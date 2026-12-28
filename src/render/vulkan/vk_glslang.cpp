/* glslang for the shader translator in Rust (src/runtime-rs/src/shaders/glslang.rs), which cannot call a C++ library
 * itself; and the renderer's own shaders, which are compiled as written (vk_glsl.h).
 *
 * The settings below are part of what a translated module is: this file's text is in the key of the translation cache. */
#include "vk_glsl.h"
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <new>
/* glslang's SPIRV-Tools validator entry (SPIRV/SpvTools.h, built in with ENABLE_OPT; the header needs the SPIRV-Tools headers,
   which the pinned package does not ship, so only this declaration is repeated) */
#ifdef FGO_SPIRV_TOOLS
namespace glslang { class TIntermediate; void SpirvToolsValidate(const TIntermediate &, std::vector<unsigned int> &, spv::SpvBuildLogger *, bool); }
#endif

using namespace fgovk;
static EShLanguage language(int stage) {
    switch (stage) {
    case ST_VERTEX: return EShLangVertex;
    case ST_TESS_CONTROL: return EShLangTessControl;
    case ST_TESS_EVAL: return EShLangTessEvaluation;
    case ST_GEOMETRY: return EShLangGeometry;
    case ST_FRAGMENT: return EShLangFragment;
    default: return EShLangCompute;
    }
}
static const EShMessages MESSAGES = (EShMessages)(EShMsgSpvRules | EShMsgVulkanRules);
/* a guest's source may have a NUL after its text, where OpenGL's compiler stops */
static int length_of(const char *source, size_t size) { const void *end = memchr(source, 0, size); return (int)(end ? (const char *)end - source : size); }
static void source_of(glslang::TShader &shader, const char *const *source, const int *length) { shader.setStringsWithLengths(source, length, 1); }
static void target_vulkan(glslang::TShader &shader, EShLanguage lang) {
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
    shader.setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_2);
    shader.setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_5);
}

namespace fgovk {
void glsl_init() { static std::once_flag once; std::call_once(once, [] { glslang::InitializeProcess(); }); }

static bool compile_owned(EShLanguage lang, const std::string &src, std::vector<uint32_t> &spirv, std::string &log) {
    glsl_init();
    glslang::TShader shader(lang);
    const char *s = src.c_str(); const int n = length_of(s, src.size());
    source_of(shader, &s, &n);
    target_vulkan(shader, lang);
    if (!shader.parse(GetDefaultResources(), 450, false, MESSAGES)) { log += shader.getInfoLog(); return false; }
    glslang::TProgram program;
    program.addShader(&shader);
    if (!program.link(MESSAGES)) { log += program.getInfoLog(); return false; }
    glslang::SpvOptions options; options.disableOptimizer = false;
    spv::SpvBuildLogger logger;
    glslang::GlslangToSpv(*program.getIntermediate(lang), spirv, &logger, &options);
    log += logger.getAllMessages();
    return !spirv.empty();
}
bool glsl_compile_vulkan_compute(const std::string &src, std::vector<uint32_t> &spirv, std::string &log) {
    return compile_owned(EShLangCompute, src, spirv, log);
}
bool glsl_compile_vulkan_graphics(bool fragment, const std::string &src, std::vector<uint32_t> &spirv, std::string &log) {
    return compile_owned(fragment ? EShLangFragment : EShLangVertex, src, spirv, log);
}
}

extern "C" {
typedef void (*fgo_take_text)(void *to, const char *data, size_t count);
typedef void (*fgo_take_words)(void *to, const uint32_t *data, size_t count);
struct fgo_glslang_program { /* the program goes before the shader it is made of */
    glslang::TShader shader; glslang::TProgram program; EShLanguage lang;
    explicit fgo_glslang_program(EShLanguage l) : shader(l), lang(l) {}
};

const char *fgo_glslang_version(void) {
    static const std::string text = [] {
        const glslang::Version v = glslang::GetVersion();
        return std::to_string(v.major) + "." + std::to_string(v.minor) + "." + std::to_string(v.patch) + (v.flavor ? v.flavor : "");
    }();
    return text.c_str();
}
/* the text (returns 1), or what is wrong with it (0) */
int fgo_glslang_preprocess(int stage, const char *source, size_t length, void *to, fgo_take_text take) {
    glsl_init();
    const EShLanguage lang = language(stage);
    glslang::TShader shader(lang);
    const int n = length_of(source, length);
    source_of(shader, &source, &n);
    shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientOpenGL, 100);
    shader.setEnvClient(glslang::EShClientOpenGL, glslang::EShTargetOpenGL_450);
    glslang::TShader::ForbidIncluder none;
    std::string text;
    const bool ok = shader.preprocess(GetDefaultResources(), 450, ECoreProfile, false, false, EShMsgDefault, &text, none);
    if (!ok) text = shader.getInfoLog();
    take(to, text.data(), text.size());
    return ok;
}
/* null: it does not compile, the log says why. The caller frees the program. */
fgo_glslang_program *fgo_glslang_compile(int stage, const char *source, size_t length, int validate, void *words_to, fgo_take_words take_words,
                                         void *log_to, fgo_take_text take_log) {
    glsl_init();
    const EShLanguage lang = language(stage);
    fgo_glslang_program *p = new (std::nothrow) fgo_glslang_program(lang);
    if (!p) return nullptr;
    std::string log;
    const int n = length_of(source, length);
    glslang::TShader &shader = p->shader;
    source_of(shader, &source, &n);
    target_vulkan(shader, lang);
    shader.setEnvInputVulkanRulesRelaxed();
    shader.setGlobalUniformBlockName("fgo_DefaultUniforms");
    shader.setGlobalUniformSet(SET_UBO);
    shader.setGlobalUniformBinding(DEFAULT_BLOCK_BINDING + (unsigned)stage);
    shader.setAutoMapLocations(true);
    shader.setAutoMapBindings(true);
    bool ok = shader.parse(GetDefaultResources(), 460, false, MESSAGES);
    if (!ok) log = shader.getInfoLog();
    if (ok) {
        p->program.addShader(&shader);
        ok = p->program.link(MESSAGES);
        if (!ok) log = p->program.getInfoLog();
    }
    if (ok && !p->program.mapIO()) { ok = false; log = std::string(p->program.getInfoLog()) + "mapIO failed\n"; }
    if (ok) {
        glslang::SpvOptions options; options.disableOptimizer = true; options.validate = validate != 0;
        spv::SpvBuildLogger logger;
        std::vector<unsigned int> words;
        glslang::GlslangToSpv(*p->program.getIntermediate(lang), words, &logger, &options);
        log = logger.getAllMessages();
        take_words(words_to, words.data(), words.size());
    }
    take_log(log_to, log.data(), log.size());
    if (!ok) { delete p; return nullptr; }
    return p;
}
/* what the validator says about another module of the same program; nothing where the package has no validator */
void fgo_glslang_validate(fgo_glslang_program *p, const uint32_t *words, size_t count, void *to, fgo_take_text take) {
#ifdef FGO_SPIRV_TOOLS
    std::vector<unsigned int> module(words, words + count);
    spv::SpvBuildLogger logger;
    glslang::SpirvToolsValidate(*p->program.getIntermediate(p->lang), module, &logger, false);
    const std::string log = logger.getAllMessages();
    take(to, log.data(), log.size());
#else
    (void)p; (void)words; (void)count; (void)to; (void)take;
#endif
}
/* the renderer's own Vulkan GLSL (stages: vertex 0, fragment 4, compute 5) */
int fgo_glslang_compile_owned(int stage, const char *source, size_t length, void *words_to, fgo_take_words take_words, void *log_to, fgo_take_text take_log) {
    std::vector<uint32_t> words; std::string log;
    const bool ok = fgovk::compile_owned(language(stage), std::string(source, length), words, log);
    take_words(words_to, words.data(), words.size());
    take_log(log_to, log.data(), log.size());
    return ok;
}
void fgo_glslang_free(fgo_glslang_program *p) { delete p; }
}
