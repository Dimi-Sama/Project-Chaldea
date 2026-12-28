/* For stream_compare.cpp: a game whose frames have a temporal reconstruction stage, as the real one's do, and an upscaler on
 * paper. The shaders are this test's own: they only have the names by which the stage is recognised (vk_temporal.cpp), so the
 * games ask for FGO_VK_TEMPORAL_ANY_REVISION=1. Most frames are as they should be; the others lack something. */
#include "vk_upscale.h"
static N upscaled, upscaler_refused, upscalers_made, upscalers_gone, not_started, stage_frames, live_requests; static std::map<std::string, N> left_to_the_game, stage_words{{"unavailable:", 0}, {" stopped:", 0}, {"could not start", 0}, {"could not be created", 0}, {"UNKNOWN revision", 0}, {" keeps ", 0}, {"backend is retired", 0}, {"live switches", 0}, {"without every composite name", 0}};

struct PaperUpscaler : UpscaleBackend {
    int which; U quality; explicit PaperUpscaler(int k, U q) : which(k), quality(q) {} ~PaperUpscaler() override { put("the upscaler is gone\n"); ++upscalers_gone; }
    int kind() const override { return which; } const char *label() const override { return which == UPSCALER_DLSS ? "Paper DLSS" : which == UPSCALER_FFX ? "Paper FSR 4" : "Paper FSR 2"; } float optimal_scale() const override { return which == UPSCALER_DLSS ? 0.58f : 0; }
    bool ensure(U rw, U rh, U w, U h, bool inverted, bool hdr, std::string *why) override { say("Ensure", rw, rh, w, h, inverted, hdr); if (!one_in(150)) return true; *why = "no context"; ++not_started; return false; }
    static void picture(const char *n, const UpscaleImage &i) { say(n, i.image, i.view, i.format, i.width, i.height); }
    bool record(VkCommandBuffer cmd, const Funcs &fn, const UpscaleFrame &f, std::string *why) override {
        say("Upscale", cmd, f.render_w, f.render_h, f.display_w, f.display_h, f.depth_inverted, f.reset); picture(" color", f.color); picture(" depth", f.depth); picture(" motion", f.motion); picture(" output", f.output); put(" %.9g %.9g %.9g %.9g %.9g %.9g %d\n", f.jitter_x, f.jitter_y, f.near_plane, f.far_plane, f.fov_y, f.sharpness, f.frame_ms == 16.67f || (f.frame_ms >= 0 && f.frame_ms <= 100));
        fn.CmdDispatch(cmd, 7, 7, 7); if (!one_in(120)) { ++upscaled; return true; } *why = "the paper is wet"; ++upscaler_refused; return false; }
    void destroy() override { put("the upscaler ends\n"); } };
static PaperUpscaler *paper_upscaler(int kind, U quality, std::string *why) { say("Upscaler", kind, quality); if (one_in(7)) { *why = one_in(4) ? std::string(2000, 'w') : "no runtime"; ++not_started; return nullptr; } ++upscalers_made; return new PaperUpscaler(kind, quality); }
void *stream_upscaler(int kind, U quality, std::string *why) { return static_cast<UpscaleBackend *>(paper_upscaler(kind, quality, why)); }
const char *stream_upscaler_name(int kind) { static const char *const NAMES[] = {"the game's TAA", "FSR 2 of paper", "DLSS of paper", "FSR of paper"}; return NAMES[kind & 3]; }
namespace fgovk { /* instead of the vendors' */
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &, std::vector<const char *> &) {} void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &, std::vector<const char *> &) {}
const char *upscaler_name(int kind) { return stream_upscaler_name(kind); } bool upscale_built(int) { return true; } bool upscale_ffx_runtime_present() { return true; }
UpscaleBackend *upscale_create_fsr2(Device *, std::string *w) { return paper_upscaler(UPSCALER_FSR2, 0, w); } UpscaleBackend *upscale_create_ffx(Device *, std::string *w) { return paper_upscaler(UPSCALER_FFX, 0, w); } UpscaleBackend *upscale_create_dlss(Device *, U q, std::string *w) { return paper_upscaler(UPSCALER_DLSS, q, w); }
}

#define WHOLE "#version 450\nout Frg { vec2 texcoord; } frg;\nvoid main(){ frg.texcoord = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)); gl_Position = vec4(frg.texcoord * 2.0 - 1.0, 0.0, 1.0); }\n"
#define PIECE "#version 450\nin Frg { vec2 texcoord; } frg;\nlayout(location = 0) out vec4 result;\n"
static const char *const STAGE_SOURCES[][2] = {
    {"#version 450\nlayout(location = 0) in vec4 a_position0;\nlayout(location = 2) in vec4 a_position1;\nout Frg { vec2 texcoord; } frg;\nlayout(std140, binding = 0) uniform Block { vec4 g_transform[4]; vec4 g_transform_prev[4]; vec4 g_jitter; float g_modifier; };\n"
     "void main(){ frg.texcoord = g_jitter.xy; gl_Position = g_transform[0] * a_position0 + g_transform_prev[1] * a_position1 * g_modifier; }\n", PIECE "void main(){ result = vec4(frg.texcoord, 0.0, 1.0); }\n"},
    {WHOLE, PIECE "layout(binding = 0) uniform sampler2D g_depth;\nuniform vec4 g_fconstants[6];\n#define g_view_from_w_div_proj g_fconstants[0]\nvec4 calculate_prev_projection(vec4 p){ return p * g_fconstants[1] + g_fconstants[5]; }\nvoid main(){ result = calculate_prev_projection(g_view_from_w_div_proj * texture(g_depth, frg.texcoord)); }\n"},
    {WHOLE, "#version 450\nin Frg { vec2 texcoord; } frg;\nlayout(location = 0) out float result_linear_depth;\nlayout(binding = 0) uniform sampler2D g_depth_sampler;\nuniform vec4 g_constants;\n#define g_linear_z_params g_constants\nvoid main(){ result_linear_depth = dot(g_linear_z_params, texture(g_depth_sampler, frg.texcoord)); }\n"},
    {WHOLE, PIECE "layout(binding = 0) uniform sampler2D g_current_sampler;\nlayout(binding = 1) uniform sampler2D g_prev_sampler;\nlayout(binding = 2) uniform sampler2D g_linear_depth_sampler;\nlayout(binding = 3) uniform sampler2D g_velocity_sampler;\nuniform vec4 g_prev_proj_from_proj_row0;\nuniform vec4 g_constants[5];\n#define g_history_resolution_scale g_constants[3].xy\n"
     "void main(){ vec2 at = frg.texcoord * g_history_resolution_scale; result = texture(g_current_sampler, at) * g_constants[4].x + texture(g_prev_sampler, at) * g_constants[4].y + texture(g_linear_depth_sampler, at) * g_prev_proj_from_proj_row0 + texture(g_velocity_sampler, at) * g_constants[0]; }\n"},
    {WHOLE, PIECE "layout(binding = 0) uniform sampler2D g_frame_sampler;\nlayout(binding = 1) uniform sampler2D g_glare_sampler;\nlayout(binding = 2) uniform sampler2D g_diffusion_sampler;\nlayout(binding = 3) uniform sampler2D g_lut_sampler0;\nvoid main(){ vec2 at = frg.texcoord; result = texture(g_frame_sampler, at) + texture(g_glare_sampler, at) + texture(g_diffusion_sampler, at) + texture(g_lut_sampler0, at); }\n"},
    {WHOLE, PIECE "layout(binding = 0) uniform sampler2D g_color_sampler;\nvoid main(){ result = texture(g_color_sampler, frg.texcoord); }\n"},
    {WHOLE, PIECE "layout(binding = 0) uniform sampler2D g_frame_sampler;\nlayout(binding = 1) uniform sampler2D g_glare_sampler;\nvoid main(){ result = texture(g_frame_sampler, frg.texcoord) * texture(g_glare_sampler, frg.texcoord); }\n"},
    {WHOLE, PIECE "uniform vec4 g_tint;\nvoid main(){ result = g_tint; }\n"}};
enum { VELOCITY, CAMERA, RESOLVE, TAA, COMPOSITE, COPY, GLARE, PLAIN, STAGES };

struct StageGame : Game {
    using Game::Game;
    U made[STAGES] = {}, fb[8] = {}; /* of the images below, each the only colour of its own */
    U color = 0, history = 0, linear = 0, motion = 0, depth = 0, taa = 0, small = 0, picture = 0, frame = 0, other = 0, wrong[6] = {}; U W = 320, H = 180; bool breaks = false; /* what the stage makes at its first frames fails */
    void link(U k) { const N n = made[k] ? made[k] : call("glCreateProgram"); if (!made[k]) for (int s = 0; s < 2; ++s) { const N x = call("glCreateShader", {s ? 0x8B30u : 0x8B31u}); const char *t = STAGE_SOURCES[k][s]; call("glShaderSource", {x, 1, at(&t), 0}); call("glCompileShader", {x}); call("glAttachShader", {n, x}); }
        call("glLinkProgram", {n}); int32_t ok = 0; call("glGetProgramiv", {n, 0x8B82, at(&ok)}); put("stage %u linked %d\n", k, ok); if (!ok) ++failures; made[k] = (U)n; }
    U target(U format) { return target(format, W, H); } U target(U format, U w, U h) { return make_texture(0x0DE1, format, w, h, 0, 1); }
    void begin_stage() {
        for (U k = 0; k < STAGES; ++k) link(k); color = target(0x881A); history = target(0x881A); linear = target(0x822E); motion = target(0x822C); depth = target(one_in(2) ? 0x8CAC : 0x8CAD); taa = target(0x881A); small = target(0x8058, 160, 90); picture = target(0x8058); frame = target(0x8058); other = target(0x8058);
        wrong[0] = target(0x8058); wrong[1] = target(0x881A, 64, 64); wrong[2] = target(0x81A5); call("glCreateTextures", {0x0DE1, 1, at(&wrong[3])}); call("glGenTextures", {2, at(&wrong[4])}); call("glTextureView", {wrong[4], 0x0DE1, motion, 0x822C, 0, 1, 0, 1}); call("glTextureView", {wrong[5], 0x0DE1, picture, 0x8058, 0, 1, 0, 1});
        const U to[8] = {color, linear, motion, taa, small, picture, frame, other}; call("glCreateFramebuffers", {8, at(fb)}); for (int k = 0; k < 8; ++k) call("glNamedFramebufferTexture", {fb[k], 0x8CE0, to[k], 0}); call("glNamedFramebufferTexture", {fb[0], 0x8D00, depth, 0});
        for (U c : {0x0BE2u, 0x0C11u, 0x0B71u, 0x0B90u, 0x8C89u, 0x8890u, 0x809Eu}) call("glDisable", {c}); call("glColorMask", {1, 1, 1, 1}); call("glPolygonMode", {0x408, 0x1B02}); }
    void pass(U program, U into, U w, U h, std::initializer_list<U> units, U times = 1) {
        U k = 0; for (U t : units) call("glBindMultiTextureEXT", {0x84C0 + k++, 0x0DE1, one_in(150) ? pick(wrong) : t}); call("glUseProgram", {made[program]}); call("glBindFramebuffer", {0x8D40, into}); const bool odd = one_in(120); call("glViewport", {odd ? 1u : 0u, 0, odd ? w - 9 : w, h});
        const U cap = one_in(90) ? pick<U>({0x0BE2, 0x0C11}) : 0; if (cap) call("glEnable", {cap}); for (; times; --times) if (one_in(9)) call("glDrawArraysInstanced", {5, 0, 4, 1}); else call("glDrawArrays", {5, 0, 4}); if (cap) call("glDisable", {cap}); }
    void constants(U program, const char *name, const float *v, U count) { call("glUseProgram", {made[program]}); const int32_t l = (int32_t)call("glGetUniformLocation", {made[program], at(name)}); if (l >= 0) call("glUniform4fv", {(N)l, count, at(v)}); }
    void request() { ++live_requests; fgo_temporal_request_set(pick<U>({0, 2, 3, 3, 4, 4, 9}), below(8), below(13)); }
    void stage_frame(bool asks) {
        ++stage_frames; const float scale = one_in(60) ? pick<float>({0.1f, 1.2f, NAN}) : pick<float>({1, 0.5f, 0.6667f, 0.75f, 0.58f}); const U w = std::min(W, (U)((float)W * scale + 0.5f)), h = std::min(H, (U)((float)H * scale + 0.5f)); const auto lacks = [] { return one_in(70); };
        if (asks && one_in(25)) request(); if (one_in(100)) link(below(STAGES)); if (one_in(12)) for (int k = 0; k < 4; ++k) step_state();
        if (!one_in(5)) { Mine &m = buffer(); float f[40]; for (float &x : f) x = real(); if (m.bytes >= 4096) put("write %u\n", fgo_buffer_write(dev, m.id, 0, f, sizeof f)); if (m.address && one_in(2)) { call("glEnableClientState", {0x936E}); const bool end = one_in(6) && m.bytes > 64; call("glBufferAddressRangeNV", {0x936F, 0, end ? m.address + m.bytes - 64 : m.address, end ? 64 : std::min<N>(m.bytes, 848)}); } else { call("glDisableClientState", {0x936E}); call("glBindBufferRange", {0x8A11, 0, m.id, 0, 160}); }
            pass(VELOCITY, fb[2], w, h, {}, 1 + below(3)); }
        for (U k = lacks() ? 0 : 1 + one_in(4); k; --k) { float c[24]; for (float &x : c) x = real(); c[1] = 0.001f * (float)below(9); c[2] = one_in(60) ? 0 : 0.3f + 0.1f * (float)below(5); c[3] = -0.002f; constants(CAMERA, "g_fconstants", c, 6); pass(CAMERA, fb[2], k > 1 ? w / 2 : w, h, {depth}); }
        if (!lacks()) { const bool reversed = one_in(2); float c[4] = {reversed ? 0 : -9.9998f, reversed ? 0.0f : 10, reversed ? 0.1f : 0, one_in(30) ? 0 : 0.0005f}; if (one_in(60)) c[1] = -1; constants(RESOLVE, "g_constants", c, 1); pass(RESOLVE, fb[1], w, h, {depth}); }
        if (!one_in(15)) { float c[20]; for (float &x : c) x = real(); c[16] = one_in(20) ? 1 : 0.1f; c[17] = 0.3f; c[18] = scale; if (!one_in(5)) constants(TAA, "g_constants", c, 5); fgo_temporal_status now{}; fgo_temporal_latest(&now); if (breaks && now.state == 1) { breaks = false; fail_at = creations + 1 + (int)below(14); } pass(TAA, one_in(80) ? 0 : fb[3], w, h, {color, history, linear, motion}, 1 + one_in(12)); }
        if (one_in(2)) pass(GLARE, fb[4], 160, 90, {taa, color}); if (one_in(8)) { call("glClear", {0x4000}); passes(); call("glDisable", {0x0C11}); }
        for (U k = lacks() ? 0 : 1 + one_in(6); k; --k) pass(COMPOSITE, one_in(70) ? fb[7] : fb[5], w, h, {taa, small, small, other});
        const bool back = one_in(3); if (!lacks()) pass(COPY, back ? 0 : fb[6], W, H, {one_in(70) ? other : picture}); for (U k = below(4); k; --k) pass(one_in(4) ? COPY : PLAIN, back ? 0 : fb[6], W, H, {frame});
        if (one_in(300)) { call("glDeleteTextures", {1, at(&motion)}); motion = target(0x822C); call("glNamedFramebufferTexture", {fb[2], 0x8CE0, motion, 0}); }
        present(); fgo_temporal_status s{}; fgo_temporal_latest(&s); put("status %u %u %u %u %u %u %.6g %u %u %.6g %s | %s\n", s.available, s.state, s.render_w, s.render_h, s.output_w, s.output_h, s.gpu_ms, s.kind, s.quality, s.optimal_scale, s.label, s.reason); }
    void step_state() { call("glLineWidth", {}, {1}); call("glFrontFace", {0x900 + below(2)}); uniforms(); }
};
/* the settings of such a game. `plain`: nothing is asked while it runs, what no game after a request can be */
static const char *const STAGE_SETTINGS[] = {"FGO_VK_TEMPORAL_ANY_REVISION", "FGO_VK_TEMPORAL_LOG", "FGO_VK_TEMPORAL_LOG_FROM", "FGO_VK_UPSCALER", "FGO_VK_UPSCALER_SHARPNESS", "FGO_UPSCALER_QUALITY", "FGO_VK_UPSCALER_JITTER_SIGN"};
static U pick_kind(N seed) { static const U KINDS[] = {2, 3, 4, 0}; return KINDS[seed / 3 % 4]; }
static void stage_settings(N seed) {
    set("FGO_VK_TEMPORAL_ANY_REVISION", seed % 9 == 6 ? "" : "1"); set("FGO_VK_TEMPORAL_LOG", seed % 2 ? "3" : ""); set("FGO_VK_TEMPORAL_LOG_FROM", seed % 4 == 1 ? "20" : ""); static const char *const KINDS[] = {"fsr2", "dlss", "fsr", "", "off", "best", "fsr2", "dlss"}; set("FGO_VK_UPSCALER", KINDS[seed % 8]);
    set("FGO_VK_UPSCALER_SHARPNESS", seed % 3 ? seed % 3 == 1 ? "0.35" : "7" : ""); set("FGO_UPSCALER_QUALITY", seed % 5 == 1 ? "balanced" : seed % 5 == 2 ? "ultra" : seed % 5 == 3 ? "fine" : ""); set("FGO_VK_UPSCALER_JITTER_SIGN", seed % 7 == 2 ? "-1" : ""); }
/* a request's number counts every game of the program: it is not looked at. What was left to the game is counted by reason */
static void stage_said(std::string &t) {
    for (auto &x : stage_words) for (size_t at = 0; (at = t.find(x.first, at)) != std::string::npos; ++at) ++x.second;
    for (size_t at = 0; (at = t.find("live request ", at)) != std::string::npos;) { at += 13; size_t n = at; while (n < t.size() && isdigit((unsigned char)t[n])) ++n; t.erase(at, n - at); }
    for (size_t at = 0; (at = t.find("frames left to the game: ", at)) != std::string::npos;) { at += 25; const std::string l = t.substr(at, t.find('\n', at) - at); for (size_t a = 0; a < l.size();) { size_t end = l.find("; ", a); if (end == std::string::npos) end = l.size(); const std::string one = l.substr(a, end - a); if (const size_t c = one.rfind(": "); c != std::string::npos) left_to_the_game[one.substr(0, c)] += strtoull(one.c_str() + c + 2, nullptr, 10); a = end + 2; } } }
