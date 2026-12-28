/* The upload ring, the guest stream's thread, the recorder, the overlay's compositor and the presentation scaler: C++ against Rust. A driver that only writes down
 * what it is asked runs the same scenarios under both, over the real backend's memory and submission; the two logs must be
 * the same text: every call, its order, its arguments, the arrays and structures they reach, the pixels a draw reads, the
 * files written, and what is said. Creations fail one after the other, too. Needs no GPU. */
#include "present_compare.h"
#include "vk_gl.h"
#include "vk_window.h"
#include "vk_upscale.h"
#include "vk_required_features.h"
#include <stdio.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include "shaders_compare_sources.h"
#include "present_compare_shaders.h"
#include "paper_driver.h"
#include "paper_gpu.h"
#include <set>
#include <thread>
using namespace fgovk;
extern "C" const char *fgo_vk_function_name(size_t at);


/* ---- recorder */
static std::atomic<uint64_t> external_calls;
static void external(VkCommandBuffer cmd, const void *funcs, int n) { ++external_calls; ((const Funcs *)funcs)->CmdDispatch(cmd, 7, (U)n, 9); }
static void random_command(Device &d, const Side *s) {
    Funcs &f = d.fn; VkCommandBuffer no = (VkCommandBuffer)0xbad; const U n = below(6);
    switch (below(50)) {
#define ONE(Name, T) f.Cmd##Name(no, any<T>()); break;
    case 0: f.CmdDraw(no, rnd(), rnd(), rnd(), rnd()); break; case 1: f.CmdDrawIndexed(no, rnd(), rnd(), rnd(), (int32_t)rnd(), rnd()); break;
    case 2: f.CmdDispatch(no, rnd(), rnd(), rnd()); break; case 3: f.CmdBindPipeline(no, any<VkPipelineBindPoint>(), any<VkPipeline>()); break;
    case 4: f.CmdBindIndexBuffer(no, any<VkBuffer>(), any<VkDeviceSize>(), any<VkIndexType>()); break; case 5: f.CmdEndRendering(no); break;
    case 6: ONE(SetCullMode, VkCullModeFlags) case 7: ONE(SetFrontFace, VkFrontFace) case 8: ONE(SetPrimitiveTopology, VkPrimitiveTopology) case 9: ONE(SetDepthTestEnable, VkBool32)
    case 10: ONE(SetDepthWriteEnable, VkBool32) case 11: ONE(SetDepthCompareOp, VkCompareOp) case 12: ONE(SetStencilTestEnable, VkBool32) case 13: ONE(SetPrimitiveRestartEnable, VkBool32)
    case 14: ONE(SetRasterizerDiscardEnable, VkBool32) case 15: ONE(SetDepthBiasEnable, VkBool32) case 16: f.CmdSetLineWidth(no, (float)rnd() / 7); break; case 17: ONE(SetDepthBoundsTestEnable, VkBool32)
    case 18: f.CmdSetStencilOp(no, any<VkStencilFaceFlags>(), any<VkStencilOp>(), any<VkStencilOp>(), any<VkStencilOp>(), any<VkCompareOp>()); break;
    case 19: f.CmdSetStencilCompareMask(no, rnd(), rnd()); break; case 20: f.CmdSetStencilWriteMask(no, rnd(), rnd()); break; case 21: f.CmdSetStencilReference(no, rnd(), rnd()); break;
    case 22: f.CmdSetDepthBounds(no, (float)rnd() / 3, (float)rnd() / 5); break; case 23: f.CmdSetBlendConstants(no, Any<float>(4).p()); break;
    case 24: f.CmdWriteTimestamp2(no, any<uint64_t>(), any<VkQueryPool>(), rnd()); break; case 25: f.CmdBeginQuery(no, any<VkQueryPool>(), rnd(), rnd()); break;
    case 26: f.CmdEndQuery(no, any<VkQueryPool>(), rnd()); break; case 27: f.CmdResetQueryPool(no, any<VkQueryPool>(), rnd(), rnd()); break;
    case 28: f.CmdFillBuffer(no, any<VkBuffer>(), any<uint64_t>(), any<uint64_t>(), rnd()); break;
    case 29: f.CmdSetViewport(no, rnd(), n, Any<VkViewport>(n).p()); break; case 30: f.CmdSetScissor(no, rnd(), n, Any<VkRect2D>(n).p()); break;
    case 31: f.CmdBindVertexBuffers2(no, rnd(), n, Any<VkBuffer>(n).p(), Any<uint64_t>(n).p(), one_in(3) ? nullptr : Any<uint64_t>(n).p(), one_in(3) ? nullptr : Any<uint64_t>(n).p()); break;
    case 32: { const U m = below(5); f.CmdBindDescriptorSets(no, any<VkPipelineBindPoint>(), any<VkPipelineLayout>(), rnd(), n, Any<VkDescriptorSet>(n).p(), m, Any<U>(m).p()); break; }
    case 33: { const U m = 1 + below(200); f.CmdPushConstants(no, any<VkPipelineLayout>(), rnd(), rnd(), m, Any<uint8_t>(m).p()); break; }
    case 34: { const U m = one_in(8) ? 65536 * (1 + below(8)) : 4 + 4 * below(500); f.CmdUpdateBuffer(no, any<VkBuffer>(), any<uint64_t>(), m, Any<uint8_t>(m).p()); break; } /* larger than a batch, too */
    case 35: f.CmdCopyBuffer(no, any<VkBuffer>(), any<VkBuffer>(), n, Any<VkBufferCopy>(n).p()); break;
    case 36: f.CmdCopyBufferToImage(no, any<VkBuffer>(), any<VkImage>(), any<VkImageLayout>(), n, Any<VkBufferImageCopy>(n).p()); break;
    case 37: f.CmdCopyImageToBuffer(no, any<VkImage>(), any<VkImageLayout>(), any<VkBuffer>(), n, Any<VkBufferImageCopy>(n).p()); break;
    case 38: f.CmdCopyImage(no, any<VkImage>(), any<VkImageLayout>(), any<VkImage>(), any<VkImageLayout>(), n, Any<VkImageCopy>(n).p()); break;
    case 39: f.CmdBlitImage(no, any<VkImage>(), any<VkImageLayout>(), any<VkImage>(), any<VkImageLayout>(), n, Any<VkImageBlit>(n).p(), any<VkFilter>()); break;
    case 40: f.CmdClearColorImage(no, any<VkImage>(), any<VkImageLayout>(), Any<VkClearColorValue>(1).p(), n, Any<VkImageSubresourceRange>(n).p()); break;
    case 41: f.CmdClearDepthStencilImage(no, any<VkImage>(), any<VkImageLayout>(), Any<VkClearDepthStencilValue>(1).p(), n, Any<VkImageSubresourceRange>(n).p()); break;
    case 42: { const U m = below(4); f.CmdClearAttachments(no, n, Any<VkClearAttachment>(n).p(), m, Any<VkClearRect>(m).p()); break; }
    case 43: case 44: { const U m = below(4), k = below(4); Any<VkMemoryBarrier2> a(n); Any<VkBufferMemoryBarrier2> b(m); Any<VkImageMemoryBarrier2> c(k);
        VkDependencyInfo i{VK_STRUCTURE_TYPE_DEPENDENCY_INFO, nullptr, rnd(), n, a.p(), m, b.p(), k, c.p()}; f.CmdPipelineBarrier2(no, &i); memset(&i, 0xdd, sizeof i); break; }
    case 45: { Any<VkRenderingAttachmentInfo> a(n), b(2); VkRenderingInfo i{VK_STRUCTURE_TYPE_RENDERING_INFO, nullptr, rnd(), any<VkRect2D>(), rnd(), rnd(), n, a.p(), one_in(2) ? nullptr : &b.v[0], one_in(2) ? nullptr : &b.v[1]};
        f.CmdBeginRendering(no, &i); memset(&i, 0xdd, sizeof i); break; }
    case 46: if (f.CmdSetColorBlendEnableEXT) f.CmdSetColorBlendEnableEXT(no, rnd(), n, Any<VkBool32>(n).p()); break;
    case 47: if (f.CmdSetColorBlendEquationEXT) f.CmdSetColorBlendEquationEXT(no, rnd(), n, Any<VkColorBlendEquationEXT>(n).p()); break;
    case 48: if (f.CmdSetColorWriteMaskEXT) f.CmdSetColorWriteMaskEXT(no, rnd(), n, Any<VkColorComponentFlags>(n).p()); break;
    case 49: s->external(&d, external, (int)below(1000)); break;
#undef ONE
    }
}
static std::string record(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d);
    const bool inline_mode = seed % 3 == 0; recording = std::this_thread::get_id(); check_thread = !inline_mode;
    if (one_in(3)) d.fn.CmdSetColorBlendEnableEXT = nullptr;
    if (one_in(3)) d.fn.CmdSetColorWriteMaskEXT = nullptr;
    const Funcs before = d.fn; std::string mine; /* what this thread sees; the driver's log is the recording thread's */
    if (!s->recorder_start(&d, inline_mode)) return "did not start"; if (s->recorder_start(&d, inline_mode)) return "started twice";
    if (d.fn.CmdDraw == before.CmdDraw || d.fn.CreateBuffer != before.CreateBuffer || (d.fn.CmdSetColorWriteMaskEXT != nullptr) != (before.CmdSetColorWriteMaskEXT != nullptr)) return "the table is wrong";
    const uint64_t frames = 2 + below(5);
    for (uint64_t frame = 1; frame <= frames; ++frame) {
        /* a failure is set while the recorder is idle, so that both see it at the same call */
        s->recorder_flush(&d); begin_result = one_in(9) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; submit_result = one_in(9) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        VkCommandBuffer cmd = (VkCommandBuffer)(uintptr_t)(0x1000 + frame); s->recorder_begin(&d, (VkCommandPool)(uintptr_t)(0x2000 + frame), cmd);
        for (U n = below(1500); n; --n) random_command(d, s);
        s->recorder_submit(&d, cmd, frame, one_in(2) ? VK_NULL_HANDLE : any<VkSemaphore>(), one_in(2) ? VK_NULL_HANDLE : any<VkSemaphore>());
        s->recorder_wait_submitted(&d, one_in(3) ? 0 : frame);
        s->recorder_flush(&d); mine += "failure " + std::to_string((int)s->recorder_failure(&d)) + "\n";
    }
    s->recorder_stop(&d); check_thread = false;
    if (memcmp(&d.fn, &before, sizeof before)) mine += "the driver's table is not back\n"; if (d.rec) mine += "a recorder is left\n";
    return text + mine;
}

/* ---- the guest stream's thread: what is queued, and what its executor sees, however the guest reuses its memory */
static const char *const COMMAND_NAMES[] = {"glUseProgram", "glVertexArrayVertexBuffer", "glBindBufferRange", "glEnable", "glColorMaski", "glDrawElements", "glBufferAddressRangeNV", "glStencilOpSeparate", "glDepthBoundsEXT", "glTextureBarrierNV",
    "glDrawElementsInstancedBaseVertex", "glDispatchCompute", "glUniform3f", "glUniform1ui", "glBindMultiTextureEXT", "glClearBufferfi", "glCopyImageSubData", "glPopDebugGroup", "glUniform1fv", "glUniform2fv",
    "glUniform3fv", "glUniform4fv", "glUniform1iv", "glUniform2iv", "glUniform3iv", "glUniform4iv", "glUniform1uiv", "glUniform2uiv", "glUniform3uiv", "glUniform4uiv", "glDrawBuffers", "glBindTextures",
    "glBindSamplers", "glMultiDrawElementsBaseVertex", "glMultiDrawElements", "glClearBufferfv", "glClearBufferiv", "glClearBufferuiv", "glMultiDrawElementsIndirectBindlessNV", "glNamedBufferSubData", "glCopyNamedBufferSubData", "glBeginQuery", "glQueryCounter", "glEndQuery",
    /* never queued */ "glGenTextures", "glGetError", "glFenceSync", "glUniform1fvx", "glUniform", "gl", "", "glNamedBufferSubDataEXT", "glReadPixels", "glMultiDrawArrays", "glGetQueryObjectiv", "glGetQueryObjectui64v", "glDeleteQueries"};
static std::string executed; static uint64_t fail_command, commands_run, queued, ring_waits; static std::atomic<bool> hold; static std::thread::id guest_thread; static void *executor_given;
static size_t reach(const char *n, const fgo_stream_args *a, int at) { /* the test's own idea of what a command reads */
    const std::string s = n; const uint64_t *i = a->i; auto n32 = [&](int k) { return (size_t)(uint32_t)i[k]; };
    if (s.find("glUniform") == 0 && s.back() == 'v' && at == 2) return n32(1) * 4 * (size_t)(s[9] - '0');
    if (s == "glDrawBuffers" && at == 1) return n32(0) * 4; if ((s == "glBindTextures" || s == "glBindSamplers") && at == 2) return n32(1) * 4;
    if (s.find("glMultiDrawElements") == 0 && s.back() != 'V') return at == 1 ? n32(4) * 4 : at == 3 ? n32(4) * 8 : at == 5 && s.back() == 'x' ? n32(4) * 4 : 0;
    if (s.find("glClearBuffer") == 0 && s.back() == 'v' && at == 2) return n32(0) == 0x1800 ? 16 : 4;
    if (s == "glMultiDrawElementsIndirectBindlessNV" && at == 2) return n32(3) * (n32(4) ? n32(4) : 24 + 24 * (1 + n32(5)));
    if (s == "glNamedBufferSubData" && at == 3) return (size_t)i[2];
    return 0; }
static uint32_t execute(void *e, const char *name, const fgo_stream_args *a, uint64_t *result) {
    while (hold.load(std::memory_order_acquire)) std::this_thread::yield();
    char b[400]; int n = snprintf(b, sizeof b, "%s%s%s", name, e == executor_given ? "" : " another executor", std::this_thread::get_id() == guest_thread ? " on the guest's thread" : ""); executed.append(b, n);
    for (int k = 0; k < 16; ++k) { const size_t bytes = reach(name, a, k); if (bytes && a->i[k]) n = snprintf(b, sizeof b, " [%zu %016llx]", bytes, (unsigned long long)hash((const void *)(uintptr_t)a->i[k], bytes)); else n = snprintf(b, sizeof b, " %llx", (unsigned long long)a->i[k]); executed.append(b, n); }
    n = snprintf(b, sizeof b, " x %016llx result %llu\n", (unsigned long long)hash(a->x, sizeof a->x), (unsigned long long)*result); executed.append(b, n); *result = 5;
    return ++commands_run == fail_command ? 2 : 0; }
extern "C" uint32_t fgo_vk_stream_short(const char *); static uint64_t lanes[2];
static std::string stream(const Side *s, uint64_t seed) {
    rng = seed; Device d; d.owner = fgo_host_thread_id(); d.log = {said, nullptr}; text.clear(); calls = 0; executed.clear(); commands_run = 0; hold = false; guest_thread = std::this_thread::get_id(); executor_given = &d;
    fail_command = one_in(4) ? 1 + below(3000) : 0; const bool small = one_in(2); s->stream_start(&d, &d, execute, small ? (size_t)1 << 20 : (size_t)8 << 20); std::string mine;
    if (!d.async) return "did not start"; if (s->stream_on_thread(&d)) mine += "this is not the stream's thread\n";
    static std::vector<uint8_t> memory((size_t)1 << 21); /* at the same address for both */ memset(memory.data(), 0xdd, memory.size()); const int commands = 6000;
    std::atomic<bool> over{false}; std::thread releases([&] { while (!over) { if (hold) { std::this_thread::sleep_for(std::chrono::milliseconds(12)); hold = false; } else std::this_thread::yield(); } });
    for (int n = 0; n < commands; ++n) {
        if (one_in(1200)) hold = true; /* the executor stops for a while: the ring fills up */
        const char *name = COMMAND_NAMES[below(sizeof COMMAND_NAMES / sizeof *COMMAND_NAMES)]; fgo_stream_args a; for (auto &v : a.i) v = one_in(3) ? any<uint64_t>() : rnd(); for (auto &v : a.x) v = any<uint64_t>();
        auto count = [&](uint32_t most) { const uint64_t high = (uint64_t)rnd() << 32; return high | (one_in(30) ? 0u - 1 - below(9) : one_in(30) ? most + 1 + below(9) : one_in(9) ? 0 : 1 + below(one_in(20) ? most : std::min(most, 40u))); };
        const std::string is = name; int pointers[3] = {-1, -1, -1};
        if (is.find("glUniform") == 0 && is.size() == 12 + (is.find("ui") != std::string::npos) && is.back() == 'v') { a.i[1] = count(4096); pointers[0] = 2; }
        else if (is == "glDrawBuffers") { a.i[0] = count(64); pointers[0] = 1; } else if (is == "glBindTextures" || is == "glBindSamplers") { a.i[1] = count(256); pointers[0] = 2; }
        else if (is.find("glMultiDrawElements") == 0 && is.back() != 'V') { a.i[4] = count(small ? 4000 : 65536); if (small && (uint32_t)a.i[4] > 4000 && (int32_t)(uint32_t)a.i[4] > 0) a.i[4] = 70000; pointers[0] = 1; pointers[1] = 3; if (is.back() == 'x') pointers[2] = 5; }
        else if (is.find("glClearBuffer") == 0 && is.back() == 'v') { a.i[0] = one_in(2) ? 0x1800 : 0x1801; pointers[0] = 2; }
        else if (is.back() == 'V' && is[2] == 'M') { a.i[3] = count(small ? 60 : 1500); if (small && (int32_t)(uint32_t)a.i[3] > 60) a.i[3] = 65537; a.i[5] = count(16); a.i[4] = one_in(2) ? 0 : one_in(9) ? 5000 : one_in(9) ? 0xffffffffu : 24 + below(400); pointers[0] = 2; }
        else if (is == "glNamedBufferSubData") { a.i[2] = one_in(30) ? any<uint64_t>() : one_in(30) ? 65535 + below(3) : one_in(9) ? 0 : 1 + below(one_in(9) ? 65536 : 600); pointers[0] = 3; }
        size_t at = 0; std::vector<std::pair<int, size_t>> places;
        for (int p : pointers) if (p >= 0) { if (one_in(15)) { a.i[p] = 0; continue; } const size_t bytes = std::min<size_t>(reach(name, &a, p), (size_t)1 << 19); a.i[p] = (uint64_t)(uintptr_t)(memory.data() + at); for (size_t k = 0; k < bytes; k += 7) memory[at + k] = (uint8_t)rnd(); places.push_back({p, bytes}); at += (bytes + 15) & ~size_t(15); }
        /* half of the commands of the direct lane go by it: only its arguments count then */
        const uint32_t lane = fgo_vk_stream_short(name); int taken; if (lane && one_in(2)) { for (U k = lane; k < 16; ++k) a.i[k] = 0; for (auto &v : a.x) v = 0; taken = s->stream_lane(&d, name, lane, a.i); ++lanes[lane == 8]; }
        else taken = s->stream_defer(&d, name, &a);
        queued += taken != 0;
        if (!fail_command) { mine += taken ? '1' : '0'; } memset(memory.data(), 0xdd, at); /* the guest reuses its memory at once */
        if (one_in(900)) { s->stream_drain(&d); const char *failed = nullptr; const uint32_t f = s->stream_failure(&d, &failed); if (fail_command) { if (f) { mine += "failure " + std::to_string(f) + (failed ? failed : " said already") + "\n"; s->stream_failure(&d, &failed); mine += failed ? failed : "once"; break; } } else if (f) mine += "a failure\n"; }
    }
    uint64_t counts[6]; s->stream_stop(&d, counts); over = true; releases.join(); ring_waits += counts[5]; if (d.async) mine += "a queue is left\n"; compared += commands_run; return executed + mine; }

/* ---- overlay and scaler */
static const char *const SETTINGS[] = {"FGO_VK_SCALER", "FGO_VK_OUTPUT", "FGO_VK_OUTPUT_CAPTURE", "FGO_VK_PRESENT_CAPTURE", "FGO_VK_FSR_SHARPNESS"};
static void read_back(const char *what, uint64_t present) { char p[1300]; snprintf(p, sizeof p, "%s/%s_%06llu.bmp", dir.c_str(), what, (unsigned long long)present);
    if (FILE *f = fopen(p, "rb")) { std::vector<uint8_t> b; int c; while ((c = fgetc(f)) != EOF) b.push_back((uint8_t)c); fclose(f); remove(p); ++files;
        put("file %s_%llu, %zu bytes %016llx header %016llx\n", what, (unsigned long long)present, b.size(), (unsigned long long)hash(b.data(), b.size()), (unsigned long long)hash(b.data(), 54)); } }
struct Case { const char *settings[5]; };
static std::string present(const Side *s, uint64_t seed, const Case &c, int fail, int frames) {
    rng = seed; Device d; setup(d); fail_at = fail;
    for (int i = 0; i < 5; ++i) set(SETTINGS[i], c.settings[i]);
    d.swap_format = one_in(2) ? VK_FORMAT_B8G8R8A8_UNORM : VK_FORMAT_R8G8B8A8_UNORM; d.swap_extent = {200 + below(300), 100 + below(300)};
    d.swap_usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (one_in(4) ? 0u : (U)VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    put("scaler %d\n", s->scaler_init(&d, dir.c_str()));
    std::vector<std::vector<uint32_t>> pixels(FGO_OVERLAY_LAYERS); uint64_t version = 1; fgo_overlay_frame frame{}; U source = 1, images = 3; uint64_t first_image = 0x9000;
    for (int n = 1; n <= frames; ++n) {
        if (one_in(3)) { frame = {}; frame.count = below(FGO_OVERLAY_LAYERS + 1);
            for (U i = 0; i < frame.count; ++i) { auto &l = frame.layer[i]; l.w = 1 + below(one_in(6) ? 900 : 60); l.h = 1 + below(one_in(6) ? 600 : 40); l.x = (int32_t)below(300) - 40; l.y = (int32_t)below(200) - 40;
                pixels[i].assign((size_t)l.w * l.h, 0); for (auto &p : pixels[i]) p = rnd(); l.version = ++version; }
        } else for (U i = 0; i < frame.count; ++i) { if (one_in(4)) { pixels[i][below((U)pixels[i].size())] ^= 1; frame.layer[i].version = ++version; } if (one_in(4)) frame.layer[i].x += 3; }
        for (U i = 0; i < frame.count; ++i) frame.layer[i].pixels = pixels[i].data();
        fgo_overlay_target t; memset(&t, 0, sizeof t); fgo_overlay_frame bad = frame; if (bad.count) { if (one_in(2)) bad.layer[bad.count - 1].w = one_in(2) ? 0 : 8193; else bad.layer[0].pixels = nullptr; }
        if (one_in(9) && bad.count) put("refused %u\n", s->overlay_set(&d, &bad, &t));
        put("set %u", s->overlay_set(&d, one_in(12) ? nullptr : &frame, &t));
        put(" target %u %u %u %u %u %u %llu %g %s %s %s\n", t.view_width, t.view_height, t.swap_width, t.swap_height, t.frame_width, t.frame_height, (unsigned long long)t.presents, t.gpu_frame_ms, t.device, t.api, t.present_mode);
        VkCommandBuffer cmd = s->cmd(&d); U w = 320, h = 180; const U tw = one_in(5) ? w : d.swap_extent.width, th = one_in(5) ? h : d.swap_extent.height; if (one_in(12)) ++source;
        const VkImage scaled = s->scaler_scale(&d, (VkImage)(uintptr_t)(0x8000 + source), VK_FORMAT_R8G8B8A8_UNORM, w, h, tw, th, &w, &h); put("scaled %llx %u %u\n", (unsigned long long)id(scaled), w, h);
        const VkImage image = (VkImage)(uintptr_t)(first_image + below(images)); const uint64_t number = d.present_count + 1;
        VkImageLayout layout = s->overlay_draw(&d, cmd, image, (int32_t)below(20), (int32_t)below(20), one_in(20) ? 0 : tw, th); put("layout %d\n", layout);
        const bool wants = s->overlay_wants(&d, number); if (wants) put("layout %d\n", s->overlay_capture(&d, cmd, image, layout, number));
        s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); if (one_in(2)) signaled = d.serial - below((U)std::min<uint64_t>(d.serial, 4));
        s->scaler_after(&d); d.present_count++; s->overlay_after(&d, dir.c_str()); read_back("output", number); read_back("overlay", number); put("barriers %llu\n", (unsigned long long)d.barriers);
        if (one_in(10)) { signaled = d.serial; s->poll(&d); s->overlay_released(&d); first_image += images; images = 2 + below(3); d.swap_extent = {200 + below(300), 100 + below(300)}; if (one_in(3)) d.swap_format = VK_FORMAT_B8G8R8A8_SRGB; }
    }
    fail_at = 0; signaled = d.serial; s->poll(&d); s->scaler_destroy(&d); s->overlay_destroy(&d);
    put("objects left %d %d\n", d.scaler != nullptr, d.overlay != nullptr); s->run_deferred(&d);
    put("memory in use %llu\n", (unsigned long long)vk_memory_release(&d));
    put("left behind: %zu\n", live.size()); return text;
}

/* ---- the window's pictures: a window that changes size, hides, loses its surface; every answer a driver can give */
static std::string display(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d); fences.clear(); PaperWindow w; d.win = &w; d.instance = (VkInstance)(uintptr_t)0x11; d.physical = (VkPhysicalDevice)(uintptr_t)0x12; d.queue_family = 2;
#define F(name) d.fn.name = f_##name;
    F(GetPhysicalDeviceSurfaceCapabilitiesKHR) F(GetPhysicalDeviceSurfaceFormatsKHR) F(GetPhysicalDeviceSurfacePresentModesKHR) F(GetPhysicalDeviceSurfaceSupportKHR) F(CreateSwapchainKHR) F(DestroySwapchainKHR) F(DestroySurfaceKHR) F(GetSwapchainImagesKHR)
    F(CreateFence) F(DestroyFence) F(WaitForFences) F(ResetFences) F(AcquireNextImageKHR) F(QueuePresentKHR)
#undef F
    const char *const kinds[] = {"", "", "fifo", "immediate", "mailbox", "other"}; set("FGO_VK_PRESENT", kinds[below(6)]); set("FGO_VK_PRESENT_CAPTURE", one_in(3) ? "2,5" : ""); for (int i = 0; i < 5; ++i) set(SETTINGS[i], i == 0 && seed % 3 == 0 ? "bilinear" : "");
    const bool failing = one_in(3), own_size = one_in(4) /* the surface lets us choose */; d.has_present_fences = one_in(2); d.preserve_aspect = one_in(2); acquire_result = present_result = fence_result = idle_result = asked_result = VK_SUCCESS; supported = VK_TRUE; next_picture = 0;
    auto surface = [&] { formats.clear(); modes.clear(); for (U n = below(4); n; --n) formats.push_back({one_in(2) ? VK_FORMAT_R8G8B8A8_SRGB : one_in(2) ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_B8G8R8A8_UNORM, one_in(4) ? VK_COLOR_SPACE_HDR10_ST2084_EXT : VK_COLOR_SPACE_SRGB_NONLINEAR_KHR});
        for (VkPresentModeKHR m : {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR}) if (one_in(2)) modes.push_back(m); caps = {}; caps.minImageCount = 1 + below(5); caps.maxImageCount = one_in(3) ? 0 : caps.minImageCount + below(3);
        caps.currentTransform = one_in(4) ? VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR; caps.supportedTransforms = caps.currentTransform | (one_in(5) ? 0u : (U)VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
        caps.supportedUsageFlags = one_in(3) ? 0x12 : 0x13; caps.minImageExtent = {50, 40}; caps.maxImageExtent = {700, 600}; pictures = one_in(40) ? (one_in(2) ? 0 : 17) : one_in(15) ? 16 : 2 + below(4); };
    auto size = [&] { w.w = one_in(12) ? 0 : 20 + below(900); w.h = one_in(12) ? 0 : 20 + below(700); caps.currentExtent = own_size ? VkExtent2D{0xFFFFFFFFu, 0xFFFFFFFFu} : one_in(9) ? VkExtent2D{w.w + 1, w.h} : VkExtent2D{w.w, w.h}; };
    surface(); size(); put("surface %d\n", (int)w.create_surface(d.instance, nullptr, &d.surface)); d.surface_generation = 1; s->scaler_init(&d, dir.c_str()); d.capture_dir = dir;
    put("create %u\n", s->display_create(&d)); std::vector<U> pixels(64, 0x80ff4020u); fgo_overlay_frame over{}; over.count = 1; over.layer[0].w = over.layer[0].h = 8; over.layer[0].version = 1; over.layer[0].pixels = pixels.data(); if (one_in(2)) { fgo_overlay_target t; s->overlay_set(&d, &over, &t); }
    for (int n = 0; n < 220; ++n) {
        if (one_in(14)) size(); if (one_in(25)) { surface(); size(); } if (one_in(30)) { ++w.generation; size(); } w.hidden = one_in(20); if (failing && one_in(12)) fail_at = creations + 1 + (int)below(16);
        const VkResult after[] = {VK_SUBOPTIMAL_KHR, VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_SURFACE_LOST_KHR}, worse[] = {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_DEVICE_LOST, VK_ERROR_UNKNOWN, VK_TIMEOUT};
        auto answer = [&](U often) { return failing && one_in(40) ? worse[below(4)] : one_in(often) ? after[below(3)] : VK_SUCCESS; }; acquire_result = answer(15); present_result = answer(15); fence_result = failing && one_in(60) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        asked_result = failing && one_in(60) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; supported = !(failing && one_in(5)); begin_result = failing && one_in(90) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; submit_result = failing && one_in(90) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        if (one_in(3)) signaled = d.serial - below((U)std::min<uint64_t>(d.serial, 4) + 1); if (one_in(3)) s->cmd(&d);
        const U wide = one_in(3) ? w.w : 1 + below(800), high = one_in(3) ? w.h : 1 + below(500); bool shown = true; const U r = s->display_present(&d, (VkImage)(uintptr_t)0x7001, VK_FORMAT_R8G8B8A8_UNORM, wide ? wide : 1, high ? high : 1, &shown); fail_at = 0;
        shown_frames += !r && shown; hidden_frames += !r && !shown; refused_frames += r != 0; const Swapchain &c = d.swap;
        put("frame %d: %u shown %d; %u pictures next %u format %d %ux%u usage %u mode %d generation %u dirty %d lost %d turned %d presented %llu made %llu renewed %llu fences %llu %llu %llu view %ux%u\n", n, r, !r && shown, c.count, c.next, (int)c.format, c.extent.width, c.extent.height, c.usage, (int)c.mode, c.generation,
            c.dirty, c.lost, c.rotated, (unsigned long long)c.presented, (unsigned long long)c.made, (unsigned long long)c.renewals, (unsigned long long)c.fences_submitted, (unsigned long long)c.fences_done, (unsigned long long)c.fence_errors, d.overlay_view.width, d.overlay_view.height);
        for (U k = 0; k < c.count; ++k) put(" %llx %llx %llx %u,", (unsigned long long)id(c.pictures[k].image), (unsigned long long)id(c.pictures[k].ready), (unsigned long long)id(c.pictures[k].shown), c.pictures[k].pending); for (U k = 0; k < c.count + 1; ++k) put(" %llx/%llu", (unsigned long long)id(c.acquisitions[k].semaphore), (unsigned long long)c.acquisitions[k].serial); put("\n");
    }
    begin_result = submit_result = VK_SUCCESS; signaled = d.serial; s->poll(&d); s->scaler_destroy(&d); s->overlay_destroy(&d); s->run_deferred(&d); put("destroy %u\n", s->display_destroy(&d, true)); d.fn.DestroySurfaceKHR(d.instance, d.surface, nullptr);
    set("FGO_VK_PRESENT_CAPTURE", ""); set("FGO_VK_PRESENT", ""); put("memory in use %llu\n", (unsigned long long)vk_memory_release(&d)); put("left behind: %zu\n", live.size()); return text; }

/* ---- the device: GPUs with and without each thing the renderer can use */
static std::string device(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d); d.surface = (VkSurfaceKHR)(uintptr_t)0x77; d.instance = (VkInstance)(uintptr_t)0x11; d.has_surface_maintenance1 = one_in(2); fail_at = one_in(20);
#define F(name) d.fn.name = f_##name;
    F(EnumeratePhysicalDevices) F(GetPhysicalDeviceProperties) F(GetPhysicalDeviceMemoryProperties) F(GetPhysicalDeviceQueueFamilyProperties) F(EnumerateDeviceExtensionProperties) F(GetPhysicalDeviceFeatures2) F(CreateDevice)
#undef F
    d.fn.GetPhysicalDeviceSurfaceSupportKHR = f_FamilyPresents; make_gpus();
    const char *const names[] = {"", "", "", "", "0", "1", "2x", "Radeon", "GeForce 1", "nothing"}, *const less[] = {"", "", "", "eds3", "border,uint8", "atomics", "all"}, *const memories[] = {"", "vram", "sysmem"};
    set("FGO_VK_DEVICE", names[below(10)]); set("FGO_VK_DISABLE", less[below(7)]); set("FGO_GLSL_NO_INT64", one_in(4) ? "1" : one_in(3) ? "0" : ""); set("FGO_VK_PASS_STATS", one_in(3) ? "1" : ""); set("FGO_VK_PRESENT_FENCES", one_in(4) ? "0" : one_in(3) ? "1" : ""); set("FGO_VK_TILE_PROPERTIES", one_in(3) ? "1" : "");
    bool pairs = false; const U r = s->device_open(&d, &pairs); devices_refused += r != 0; put("open %u\n", r);
    if (!r) { put("%llx %llx family %u pairs %d name %s; %d%d%d%d%d%d%d%d%d\n", (unsigned long long)id(d.physical), (unsigned long long)id(d.device), d.queue_family, pairs, d.device_name.c_str(), d.has_eds3, d.has_custom_border, d.has_atomic_float, d.float_atomic_add, d.has_index_uint8, d.has_maintenance5, d.has_present_fences, d.has_memory_budget, d.has_tiles);
        many("core", &d.f10, 1); show("11", (VkBaseOutStructure *)&d.f11); show("12", (VkBaseOutStructure *)&d.f12); show("13", (VkBaseOutStructure *)&d.f13); put("%u %u %u\n", d.props.deviceID, d.props.apiVersion, d.memory.memoryTypeCount); }
    /* where the game's buffers go */
    for (int n = 0; n < 8; ++n) { d.memory = {}; d.memory.memoryHeapCount = 1 + below(3); for (U k = 0; k < d.memory.memoryHeapCount; ++k) d.memory.memoryHeaps[k] = {1 + below(6) * 1000ull, one_in(2) ? (VkMemoryHeapFlags)VK_MEMORY_HEAP_DEVICE_LOCAL_BIT : 0u};
        d.memory.memoryTypeCount = below(7); for (U k = 0; k < d.memory.memoryTypeCount; ++k) d.memory.memoryTypes[k] = {below(16), below(d.memory.memoryHeapCount)}; set("FGO_VK_HOST_BUFFERS", memories[below(3)]); put("memory type %d\n", s->host_memory(&d)); }
    for (const char *n : {"FGO_VK_DEVICE", "FGO_VK_DISABLE", "FGO_GLSL_NO_INT64", "FGO_VK_PASS_STATS", "FGO_VK_PRESENT_FENCES", "FGO_VK_TILE_PROPERTIES", "FGO_VK_HOST_BUFFERS"}) set(n, "");
    return text; }

#ifdef _WIN32
#include <windows.h>
/* `present_compare <dir> gpus`: what both ask of the GPUs of this computer; no device is made */
static int real_gpus(const Side *cxx, const Side *rust) {
    HMODULE m = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); auto get = m ? (PFN_vkGetInstanceProcAddr)(void (*)(void))GetProcAddress(m, "vkGetInstanceProcAddr") : nullptr; if (!get) { puts("no Vulkan here"); return 1; }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_3; VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ii.pApplicationInfo = &app;
    const char *wanted[] = {VK_KHR_SURFACE_EXTENSION_NAME, "VK_KHR_win32_surface", VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME}; ii.enabledExtensionCount = 4; ii.ppEnabledExtensionNames = wanted; VkInstance instance;
    if (((PFN_vkCreateInstance)get(nullptr, "vkCreateInstance"))(&ii, nullptr, &instance)) { puts("no instance"); return 1; }
    int different = 0;
    for (const char *which : {"", "0", "1"}) { std::string seen[2]; set("FGO_VK_DEVICE", which);
        for (int k = 0; k < 2; ++k) { Device d; setup(d); d.instance = instance; d.surface = (VkSurfaceKHR)(uintptr_t)0x77; d.has_surface_maintenance1 = true; fail_at = 0;
#define F(name) d.fn.name = (PFN_vk##name)get(instance, "vk" #name);
            F(EnumeratePhysicalDevices) F(GetPhysicalDeviceProperties) F(GetPhysicalDeviceMemoryProperties) F(GetPhysicalDeviceQueueFamilyProperties) F(EnumerateDeviceExtensionProperties) F(GetPhysicalDeviceFeatures2)
#undef F
            d.fn.CreateDevice = f_CreateDevice; d.fn.GetPhysicalDeviceSurfaceSupportKHR = [](VkPhysicalDevice, U, VkSurfaceKHR, VkBool32 *ok) -> VkResult { *ok = 1; return VK_SUCCESS; };
            bool pairs = false; const U r = (k ? rust : cxx)->device_open(&d, &pairs); put("%u family %u pairs %d flags %d%d%d%d%d%d%d%d%d\n", r, d.queue_family, pairs, d.has_eds3, d.has_custom_border, d.has_atomic_float, d.float_atomic_add, d.has_index_uint8, d.has_maintenance5, d.has_present_fences, d.has_memory_budget, d.has_tiles);
            if (!r) { many("properties", (const uint8_t *)&d.props, offsetof(VkPhysicalDeviceProperties, limits)); many("memory", &d.memory, 1); many("core", &d.f10, 1); show("11", (VkBaseOutStructure *)&d.f11); show("12", (VkBaseOutStructure *)&d.f12); show("13", (VkBaseOutStructure *)&d.f13); put("buffers in %d\n", (k ? rust : cxx)->host_memory(&d)); }
            seen[k] = text; }
        printf("GPU '%s': %s\n", which, seen[0] == seen[1] ? "the same" : "DIFFERENT"); if (seen[0] != seen[1] || !*which) printf("%s\n", seen[0].c_str()); if (seen[0] != seen[1]) { ++different; printf("--- Rust\n%s\n", seen[1].c_str()); } }
    return different; }
#endif

/* ---- the upload ring: where everything goes, whatever the GPU has completed; its chunks are made short */
static uint64_t ring_places, ring_exhausted, ring_most;
static std::string ring(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d); unread = true; fail_at = one_in(4) ? 1 + (int)below(30) : 0; put("start %d\n", s->ring_start(&d)); const bool patient = one_in(3); /* long recordings */
    for (int n = 0; n < 4000; ++n) {
        for (auto &c : d.ring) c.size = std::min<uint64_t>(c.size, 1u << 16); if (d.ring.empty()) break;
        const uint64_t bytes = one_in(400) ? (32ull << 20) + 1 + below(99) : one_in(20) ? 60000 + below(5000) : one_in(50) ? 0 : 1 + below(one_in(3) ? 20000 : 600), align = one_in(3) ? 256 : one_in(2) ? 1u << below(12) : below(3);
        VkBuffer b = VK_NULL_HANDLE; uint64_t o = 0; void *m = nullptr; const bool ok = s->ring_alloc(&d, bytes, align, &b, &o, &m);
        put("%d %llx at %llu mapped %llx; chunk %u of %zu epoch %llu cycle %llu serial %llu used %llu\n", ok, (unsigned long long)id(b), (unsigned long long)o, (unsigned long long)(uintptr_t)m, d.ring_current, d.ring.size(),
            (unsigned long long)d.ring_epoch, (unsigned long long)d.ring[d.ring_current].cycle, (unsigned long long)d.ring[d.ring_current].serial, (unsigned long long)d.ring[d.ring_current].used);
        if (ok) ++ring_places; else ++ring_exhausted; ring_most = std::max<uint64_t>(ring_most, d.ring.size());
        if (one_in(9)) { auto &c = d.ring[below((U)d.ring.size())]; if (!c.retiring && c.used) c.serial = std::max(c.serial, s->recording_serial(&d)); } /* a block that did not change */
        if (!ok || one_in(patient ? 900 : 12)) { s->cmd(&d); s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); if (one_in(4)) signaled = std::max(signaled, d.serial - below((U)std::min<uint64_t>(d.serial, 9))); }
    }
    for (auto &c : d.ring) put("chunk %llx cycle %llu serial %llu used %llu retiring %u\n", (unsigned long long)id(c.handle), (unsigned long long)c.cycle, (unsigned long long)c.serial, (unsigned long long)c.used, (unsigned)c.retiring);
    fail_at = 0; s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = d.serial; s->poll(&d); s->run_deferred(&d); s->ring_release(&d);
    put("chunks %zu memory in use %llu\n", d.ring.size(), (unsigned long long)vk_memory_release(&d)); put("left behind: %zu\n", live.size()); unread = false; return text; }

/* ---- the guest's buffers: against each other, and against what the bytes must be */
static uint64_t buffer_calls, buffer_bytes, buffer_refusals, buffers_wrong;
static std::string guest_buffers(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d); copying = true; d.fn.GetBufferDeviceAddress = f_GetBufferDeviceAddress; d.host_buffer_type = (int)below(4) - 1; s->ring_start(&d);
    struct Mine { Buffer b; std::vector<uint8_t> bytes; }; std::vector<std::unique_ptr<Mine>> all; std::vector<uint8_t> data(70000), out(70000);
    for (int n = 0; n < 700; ++n) {
        if (one_in(25)) fail_at = creations + 1 + (int)below(2); begin_result = one_in(40) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; submit_result = one_in(40) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        const U what = all.empty() ? 0 : below(12); U r = 0; ++buffer_calls;
        if (what == 0) { auto m = std::make_unique<Mine>(); const uint64_t bytes = 1 + below(one_in(4) ? 60000 : 900); r = s->buffer_create(&d, bytes, one_in(2), &m->b); put("new %u", r);
            if (!r) { m->bytes.resize((size_t)bytes); memset(contents(id(m->b.handle)), 0, (size_t)bytes); all.push_back(std::move(m)); } }
        else { Mine &m = *all[below((U)all.size())]; const uint64_t size = m.bytes.size(), at = below((U)size + 1), bytes = one_in(15) ? size - at + 1 + below(9) : one_in(20) ? 0 : below((U)(size - at) + 1);
            if (what < 6) { for (uint64_t k = 0; k < bytes; ++k) data[(size_t)k] = (uint8_t)rnd(); r = s->buffer_write(&d, &m.b, at, data.data(), bytes); if (!r) memcpy(m.bytes.data() + at, data.data(), (size_t)bytes); }
            else if (what < 8) { const bool same = one_in(6); Mine &t = same ? m : *all[below((U)all.size())]; const uint64_t to = below((U)t.bytes.size() + 1); r = s->buffer_copy(&d, &m.b, at, &t.b, to, bytes); if (!r) memmove(t.bytes.data() + to, m.bytes.data() + at, (size_t)bytes); }
            else if (what < 10) { memset(out.data(), 0xee, out.size()); r = s->buffer_read(&d, &m.b, at, out.data(), bytes); many("read", out.data(), (size_t)std::min<uint64_t>(bytes, out.size())); buffer_bytes += r ? 0 : bytes;
                if (!r && memcmp(out.data(), m.bytes.data() + at, (size_t)bytes)) { ++buffers_wrong; put("WRONG BYTES\n"); } }
            else if (what == 10) put("address %llx", (unsigned long long)s->buffer_address(&d, &m.b));
            else { s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = d.serial; s->poll(&d); }
            put("; %llu of %llu at %llu: %u; fresh %d seen %d address %llx\n", (unsigned long long)bytes, (unsigned long long)size, (unsigned long long)at, r, m.b.fresh, m.b.host_visible, (unsigned long long)m.b.address); }
        buffer_refusals += r != 0; fail_at = 0;
    }
    begin_result = submit_result = VK_SUCCESS; for (auto &m : all) { const bool same = !memcmp(contents(id(m->b.handle)), m->bytes.data(), m->bytes.size()); buffers_wrong += !same; put("at last %d\n", same); d.fn.DestroyBuffer(d.device, m->b.handle, nullptr); vk_free(&d, m->b.mem); }
    s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = d.serial; s->poll(&d); s->run_deferred(&d); s->ring_release(&d); put("memory in use %llu\n", (unsigned long long)vk_memory_release(&d)); put("left behind: %zu\n", live.size()); copying = false; return text; }

/* ---- submissions: what is recorded, waited for, timed and put off, with the GPU ahead or behind, refusals, and the recording thread */
static uint64_t submitted, waited, late_waits, spans_taken, spans_most, put_off, refused;
static std::string submissions(const Side *s, uint64_t seed) {
    rng = seed; Device d; setup(d); d.sub = Submissions{}; d.queue_family = 3; unread = true; std::string ran; /* what was put off, in its order */
    fail_at = seed % 4 == 0 ? 1 + (int)(seed / 4 % 20) : 0; const int started = (int)s->submissions_start(&d); fail_at = 0;
    put("start %d count %u timestamps %d\n", started, d.sub.count, d.sub.timestamps != VK_NULL_HANDLE);
    if (!started) {
        s->ring_start(&d); const bool thread = seed % 3 == 0, failing = one_in(2), taking = one_in(2); if (thread) s->recorder_start(&d, one_in(2)); int made = 0;
        std::function<void(int)> put_one = [&](int chain) { const int n = made++; ++put_off; s->defer(&d, [&, n, chain] { ran += std::to_string(n) + " "; if (chain) put_one(chain - 1); }); };
        for (int n = 0; n < (taking ? 1500 : 5000); ++n) {
            if (thread) s->recorder_flush(&d); /* one thread at a time writes the log */
            begin_result = failing && one_in(60) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; submit_result = failing && one_in(60) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
            wait_result = one_in(8) ? VK_TIMEOUT : failing && one_in(20) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS; const U what = below(16); uint64_t got = 0;
            if (what < 5) got = id(s->cmd(&d));
            else if (what < 8) { const uint64_t before = d.sub.submitted; got = s->submit(&d, one_in(3) ? any<VkSemaphore>() : VK_NULL_HANDLE, one_in(3) ? any<VkSemaphore>() : VK_NULL_HANDLE); submitted += d.sub.submitted - before; refused += got != 0; }
            else if (what == 8) { signaled = std::max(signaled, d.serial - below((U)std::min<uint64_t>(d.serial, 9) + 1)); s->poll(&d); }
            else if (what == 9) { bool late = false; const uint64_t w = d.sub.waits; got = s->wait(&d, d.serial - below((U)std::min<uint64_t>(d.serial, 4) + 1), one_in(2) ? UINT64_MAX : 5000, one_in(4) ? nullptr : &late); got = got * 2 + late; late_waits += late; waited += d.sub.waits - w; }
            else if (what < 13) put_one(0);
            else if (what == 13) s->collect(&d);
            else if (what == 14 && taking && one_in(3)) { uint64_t ns = 7; const U k = s->take(&d, d.serial - below((U)std::min<uint64_t>(d.serial, 6) + 1), &ns); spans_taken += k; got = k * 1000003ull + ns; }
            else if (what == 15 && one_in(40)) { if (thread) s->recorder_flush(&d); signaled = d.serial; s->poll(&d); put_one(3); s->run_deferred(&d); }
            if (thread) s->recorder_flush(&d); const Submissions &u = d.sub; spans_most = std::max<uint64_t>(spans_most, u.span_count);
            put("%u: %llu; serial %llu done %llu recording %llu open %llx at %u timing %u next %u submitted %llu waits %llu put off %zu spans %u ring %llu; ran %s\n", what, (unsigned long long)got, (unsigned long long)u.serial, (unsigned long long)u.completed,
                (unsigned long long)s->recording_serial(&d), (unsigned long long)id(u.open_cmd), u.open, u.timing, u.next, (unsigned long long)u.submitted, (unsigned long long)u.waits, s->deferred(&d), u.span_count,
                (unsigned long long)d.ring[d.ring_current].serial, ran.c_str()); ran.clear();
            for (auto &c : u.contexts) put(" %llu/%llu", (unsigned long long)c.serial, (unsigned long long)c.timed); for (U k = 0; k < u.span_count; ++k) put(" %llu:%llu", (unsigned long long)u.spans[k].serial, (unsigned long long)u.spans[k].ns); put("\n");
        }
        if (thread) { s->recorder_flush(&d); s->recorder_stop(&d); }
        s->run_deferred(&d); put("at last %s, %zu left\n", ran.c_str(), s->deferred(&d)); s->ring_release(&d); vk_memory_release(&d);
    }
    s->submissions_release(&d); put("left behind: %zu\n", live.size()); unread = false; return text; }

/* ---- the guest's images: every format with every kind of pixels, then anything */
static uint64_t can_seed, images_made, images_refused, uploads_done, uploads_refused, texels_staged, views_made, samplers_made;
static VKAPI_ATTR void VKAPI_CALL f_FormatFeatures(VkPhysicalDevice p, VkFormat f, VkFormatProperties *out) { say("FormatProperties", p, f); const uint64_t key[2] = {can_seed, (uint64_t)f}; *out = {}; out->optimalTilingFeatures = (U)(hash(key, sizeof key) >> 13); }
static const U INTERNAL[] = {0x8058, 0x8C43, 0x8056, 0x8059, 0x8229, 0x822A, 0x822B, 0x822C, 0x822D, 0x822E, 0x822F, 0x8230, 0x8231, 0x8232, 0x8233, 0x8234, 0x8235, 0x8236, 0x8237, 0x8238, 0x8239, 0x823A, 0x823B, 0x823C, 0x8814, 0x881A,
    0x8C3A, 0x8D70, 0x8D82, 0x8D76, 0x8D88, 0x8D7C, 0x8D8E, 0x805B, 0x8F97, 0x81A5, 0x81A6, 0x8CAC, 0x8CAD, 0x88F0, 0x8D48, 0x83F0, 0x83F1, 0x83F2, 0x83F3, 0x8C4C, 0x8C4D, 0x8C4E, 0x8C4F, 0x8DBB, 0x8DBC, 0x8DBD, 0x8DBE, 0x8E8C, 0x8E8D, 0x8E8E, 0x8E8F};
static const U LAYOUTS[] = {0x1901, 0x1902, 0x1903, 0x1904, 0x1906, 0x1907, 0x1908, 0x80E0, 0x80E1, 0x8227, 0x8228, 0x84F9, 0x8D94, 0x8D98, 0x8D99, 0x8D9B};
static const U TYPES[] = {0x1400, 0x1401, 0x1402, 0x1403, 0x1404, 0x1405, 0x1406, 0x140B, 0x8033, 0x8034, 0x8035, 0x8036, 0x8362, 0x8363, 0x8364, 0x8365, 0x8366, 0x8367, 0x8368, 0x8C3B, 0x8C3E, 0x84FA, 0x8DAD};
static const U TARGETS[] = {0x0DE0, 0x0DE1, 0x806F, 0x84F5, 0x8513, 0x8C18, 0x8C1A, 0x9009, 0x8C2A};
static uint64_t textures_shown, textures_deleted, texels_made, handles_made, handles_refused, dummies_made, inits_failed; static U indexing_limit;
static VKAPI_ATTR void VKAPI_CALL f_IndexingLimits(VkPhysicalDevice p, VkPhysicalDeviceProperties2 *out) { say("Properties2", p, out->sType); auto *i = (VkPhysicalDeviceDescriptorIndexingProperties *)out->pNext; say(" next", i->sType, i->pNext);
    i->maxPerStageDescriptorUpdateAfterBindSamplers = indexing_limit; i->maxPerStageDescriptorUpdateAfterBindSampledImages = 1u << 20; i->maxDescriptorSetUpdateAfterBindSamplers = 1000000; i->maxDescriptorSetUpdateAfterBindSampledImages = indexing_limit + 7; }
struct Pictures {
    Device d; GLExec e; std::vector<U> all, samplers; std::vector<uint8_t> pixels; const Side *s; U names = 0; bool ready;
    Pictures(const Side *side, uint64_t seed, int fail = 0) : s(side) {
        rng = seed; can_seed = seed; setup(d); d.fn.GetPhysicalDeviceFormatProperties = f_FormatFeatures; d.fn.GetPhysicalDeviceProperties2 = f_IndexingLimits; d.fn.CreateBufferView = f_CreateBufferView; d.fn.DestroyBufferView = f_DestroyBufferView;
        d.physical = (VkPhysicalDevice)(uintptr_t)0x77; d.has_custom_border = one_in(2); d.props.limits.maxSamplerLodBias = 15; d.props.limits.maxSamplerAnisotropy = 16; d.props.limits.maxTexelBufferElements = 5000; d.f12.descriptorBindingUpdateUnusedWhilePending = one_in(2);
        indexing_limit = pick<U>({24u, 700u, 1u << 20}); d.desc.width = 64; d.desc.height = 48; d.sub = Submissions{}; s->submissions_start(&d);
        e.d = &d; e.log = d.log; s->ring_start(&d); pixels.resize(1 << 20); for (size_t k = 0; k + 4 <= pixels.size(); k += 4) { U v = rnd(); if (k % 16 < 8) v = (v & 0x807fffff) | (100 + v % 46) << 23; /* halves are there */ if (k % 64 == 8) v &= 0xffffe000 | (v & 1 ? 0x1000 : 0); memcpy(&pixels[k], &v, 4); }
        fail_at = fail ? creations + fail : 0; ready = s->objects_init(&e); fail_at = 0; inits_failed += !ready; told("init", ready);
        if (ready) { say(" shared", e.bindless_layout, e.empty_layout, e.bindless_set, e.defaults, e.zero_buffer, e.default_texel[0], e.default_texel[1], e.default_texel[2], e.fb0_width, e.fb0_height); state(*e.fb0_color); state(*e.fb0_depth); many(" defaults", bytes_of(id(e.defaults)), 48); many(" zeros", bytes_of(id(e.zero_buffer)), 65536); } }
    void told(const char *what, uint64_t r) { put("%s: %llx; error %x epoch %llu images %llu views %llu samplers %llu uploads %llu/%llu barriers %llu\n", what, (unsigned long long)r, e.error, (unsigned long long)e.tex_epoch, (unsigned long long)e.stats.images, (unsigned long long)e.stats.image_views, (unsigned long long)e.stats.samplers,
        (unsigned long long)e.stats.texture_uploads, (unsigned long long)e.stats.texture_upload_bytes, (unsigned long long)d.barriers); e.error = 0; frame_forget(&e); }
    void state(const Texture &t) { say(" texture", t.name, t.target, t.allocated, t.allocated ? t.image : VK_NULL_HANDLE, t.mem.memory, t.mem.offset, t.format, t.internal, t.width, t.height, t.depth, t.layers, t.levels, t.aspect, t.depth_format, t.stencil_format, t.compressed, t.rgba4, t.view, t.view_type, t.generation);
        say("  more", t.view_min_level, t.view_min_layer, t.root ? t.root->name : 0, t.root ? t.root->image : VK_NULL_HANDLE, t.buffer, t.buffer_offset, t.buffer_size, t.buffer_view, t.buffer_generation, t.base_level, t.max_level, t.ds_mode, t.swizzle[0], t.swizzle[3], t.params.min_filter, t.params.compare_func); many("  sampler", &t.params, 1); }
    Texture *get(U name) { return (Texture *)s->texture(&e, name); }
    Texture *some(bool stored = true) { for (int k = 0; k < 9; ++k) { Texture *t = all.empty() ? nullptr : get(all[below((U)all.size())]); if (t && (t->allocated || !stored)) return t; } return e.fb0_color; }
    Texture *fresh(U target) { all.push_back(++names); Texture *t = (Texture *)s->texture_create(&e, names, target); put("same %d\n", t == get(names)); return t; }
    U create(U target, U internal, U levels, U w, U h, U dd) { Texture *t = fresh(target); const U r = s->texture_storage(&e, t, levels, internal, w, h, dd); told("create", r); state(*t); if (t->allocated) ++images_made; else ++images_refused; return r; }
    void upload(Texture *t, U level, const int32_t (&at)[3], const U (&size)[3], U format, U type, const void *from, uint64_t cb, bool compressed) {
        const uint64_t before = e.stats.texture_upload_bytes, n = e.stats.texture_uploads; const U r = s->texture_upload(&e, t, level, at, size, format, type, from, cb, compressed); told("upload", r);
        if (e.stats.texture_uploads != n) { const uint64_t bytes = e.stats.texture_upload_bytes - before; many(" staged", bytes_of(id(staged_in)) + staged_at, (size_t)bytes); ++uploads_done; texels_staged += bytes; } else ++uploads_refused; }
    void rules() { State &g = e.s; g.unpack_alignment = 1u << below(4); g.unpack_row_length = one_in(4) ? 1 + below(40) : 0; g.unpack_skip_rows = one_in(5) ? below(4) : 0; g.unpack_skip_pixels = one_in(5) ? below(6) : 0; g.unpack_image_height = one_in(6) ? 1 + below(20) : 0; }
    std::string end() { fail_at = 0; begin_result = submit_result = VK_SUCCESS; signaled = d.serial + 1; s->objects_shutdown(&e); s->objects_shutdown(&e); put("objects %d epoch %llu\n", e.objects != nullptr, (unsigned long long)e.tex_epoch);
        s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = d.serial; s->poll(&d); s->run_deferred(&d); s->ring_release(&d); s->submissions_release(&d); put("memory in use %llu\n", (unsigned long long)vk_memory_release(&d)); put("left behind: %zu\n", live.size()); return settled(text); }
    void turn() { s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = std::max(signaled, d.serial - below((U)std::min<uint64_t>(d.serial, 4) + 1)); s->poll(&d); }
};
static std::string conversions(const Side *s, uint64_t seed) {
    Pictures p(s, seed);
    for (U internal = 0; internal < 0xA000; ++internal) { bool k[4] = {}; const VkFormat f = s->format(internal, k, k + 1, k + 2, k + 3); if (f != VK_FORMAT_UNDEFINED) say("format", internal, f, k[0], k[1], k[2], k[3], s->format(internal, nullptr, nullptr, nullptr, nullptr)); }
    for (U internal : INTERNAL) { if (p.create(0x0DE1, internal, 1, 64, 64, 1)) continue; Texture *t = p.get(p.names); if (!t->allocated) continue;
        s->handle_resident(&p.e, s->handle(&p.e, t->name, 0), true); p.told("resident", s->handle_count(&p.e)); /* with a sampler for whole numbers, or not */
        for (U format : LAYOUTS) for (U type : TYPES) { p.rules(); const int32_t at[3] = {(int32_t)below(9), (int32_t)below(9), 0}; const U size[3] = {1 + below(33), 1 + below(5), 1}; p.upload(t, 0, at, size, format, type, p.pixels.data() + 16 * below(9000), 0, false); }
        t->buffer_offset = 256; s->texture_texels(&p.e, t, (VkBuffer)(uintptr_t)0x990, 100000, 5); s->texture_texels(&p.e, t, (VkBuffer)(uintptr_t)0x990, 1003, 6); p.state(*t); p.turn(); }
    if (!p.create(0x0DE1, 0x822D, 1, 4096, 64, 1)) { p.e.s = State(); const int32_t at[3] = {}; const U size[3] = {4096, 64, 1}; p.upload(p.get(p.names), 0, at, size, 0x1903, 0x1406, p.pixels.data(), 0, false); }
    return p.end(); }
static std::string images(const Side *s, uint64_t seed) {
    Pictures p(s, seed); float few[] = {0, 0, 0, 1, 1, 0.5f, -0.0f, NAN};
    auto lod = [&] { return one_in(12) ? NAN : one_in(5) ? pick(few) : ((float)below(4000) - 2000) / 97; };
    auto sampler = [&](SamplerState &st) { const U filters[] = {0x2600, 0x2601, 0x2700, 0x2701, 0x2702, 0x2703, 0}, wraps[] = {0x2901, 0x812F, 0x812D, 0x8370, 0x8743, 0x2900};
        st.min_filter = pick(filters); st.mag_filter = pick(filters); st.wrap_s = pick(wraps); st.wrap_t = pick(wraps); st.wrap_r = pick(wraps); if (!one_in(3)) { st.min_lod = lod(); st.max_lod = lod(); st.lod_bias = lod(); } st.max_aniso = one_in(2) ? 1 : lod();
        const U color = below(5); for (int k = 0; k < 4; ++k) st.border[k] = color == 0 ? 0.0f : color == 1 ? (k == 3 ? 1.0f : -0.0f) : color == 2 ? 1.0f : pick(few); st.compare_mode = one_in(2) ? 0x884E : 0; st.compare_func = one_in(12) ? rnd() : 0x0200 + below(9); };
    for (int n = 0; n < 1200; ++n) {
        if (one_in(25)) fail_at = creations + 1 + (int)below(2); begin_result = one_in(40) ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS; submit_result = one_in(40) ? VK_ERROR_DEVICE_LOST : VK_SUCCESS;
        const U what = below(24);
        if (what < 3) p.create(pick(TARGETS), one_in(20) ? rnd() % 0x9000 : pick(INTERNAL), one_in(30) ? 0 : 1 + below(6), one_in(40) ? 0 : 1 + below(90), one_in(40) ? 0 : 1 + below(90), one_in(40) ? 0 : 1 + below(12));
        else if (what == 3) { Texture *from = p.some(!one_in(12)); if (!one_in(12) && from->name) { p.fresh(one_in(2) ? 0 : pick(TARGETS)); } const U l = below(from->levels), a = below(from->layers), r = s->texture_show(&p.e, one_in(20) ? 999999 : p.names, pick(TARGETS), one_in(20) ? 999999 : from->name, one_in(20) ? 5 : one_in(3) ? pick(INTERNAL) : from->internal, l, 1 + below(from->levels - l), a, 1 + below(from->layers - a));
            p.told("show", r); if (Texture *t = p.get(p.names)) { p.state(*t); textures_shown += t->root != nullptr; } }
        else if (what < 9) { static Texture empty; Texture *t = one_in(60) ? nullptr : one_in(60) ? &empty : p.some(); p.rules(); const U k = t ? below(t->levels) : 0;
            const U size[3] = {one_in(40) ? 0 : 1 + below(t ? std::max(1u, t->width >> k) : 4), one_in(40) ? 0 : 1 + below(t ? std::max(1u, t->height >> k) : 4), one_in(40) ? 0 : 1 + below(t ? std::max(t->depth, t->layers) : 1)};
            const int32_t at[3] = {(int32_t)(4 * below(3)), (int32_t)(4 * below(3)), (int32_t)below(3)}; const bool packed = (t && t->compressed) != one_in(30);
            U format = pick(LAYOUTS), type = pick(TYPES); if (one_in(2)) { format = pick<U>({0x1908u, 0x1908u, 0x80E1u, 0x1903u, 0x8227u}); type = pick<U>({0x1401u, 0x1406u, 0x140Bu, 0x1403u}); }
            p.upload(t, one_in(30) ? k + 9 : k, at, size, format, type, one_in(40) ? nullptr : p.pixels.data() + 16 * below(500), packed ? (one_in(2) ? 0 : one_in(3) ? 7 : 1 << 20) : 0, packed); }
        else if (what < 12) { Texture *t = one_in(40) ? nullptr : p.some(!one_in(20)); const VkImageAspectFlags a = one_in(3) || !t ? (VkImageAspectFlags)(1u << below(3)) : t->aspect; const U l = t ? below(t->levels) : 0, a0 = t ? below(t->layers) : 0; const VkFormat f = one_in(2) && t ? t->format : vk_format_of(pick(INTERNAL), nullptr, nullptr, nullptr, nullptr);
            const U ln = t ? 1 + below(t->levels - l) : 1, an = t ? 1 + below(t->layers - a0) : 1; const VkImageViewType k = (VkImageViewType)below(7); VkImageView v = s->texture_view(&p.e, t, l, ln, a0, an, k, a, f); p.told("view", id(v)); views_made += v != VK_NULL_HANDLE; v = s->texture_view(&p.e, t, l, ln, a0, an, k, a, f); p.told("again", id(v)); }
        else if (what < 14) { Texture &t = *p.some(!one_in(20)); if (!one_in(4)) s->texture_invalidate(&p.e, &t); t.base_level = one_in(2) ? 0 : below(8); t.max_level = one_in(2) ? 1000 : below(8); t.ds_mode = one_in(2) ? 0x1901 : 0x1902; if (one_in(2)) sampler(t.params);
            for (U &c : t.swizzle) c = one_in(3) ? pick<U>({0u, 1u, 0x1903u, 0x1904u, 0x1905u, 0x1906u, 0x1907u}) : 0x1903 + (U)(&c - t.swizzle); VkImageView v = s->texture_sampled_view(&p.e, one_in(40) ? nullptr : &t); p.told("sampled", id(v)); p.state(t); views_made += v != VK_NULL_HANDLE; }
        else if (what < 16) { SamplerState st; sampler(st); const bool whole = one_in(3); VkSampler v = s->sampler_for(&p.e, &st, whole); p.told("sampler", id(v)); samplers_made += v != VK_NULL_HANDLE; v = s->sampler_for(&p.e, &st, whole); p.told("again", id(v)); }
        else if (what == 16) { const U name = one_in(20) ? 888888 : p.some(false)->name; const bool r = s->texture_delete(&p.e, name); textures_deleted += r; p.told("delete", r); put("there %d\n", p.get(name) != nullptr); }
        else if (what == 17) { if (one_in(2) || p.samplers.empty()) { p.samplers.push_back(++p.names); s->sampler_create(&p.e, p.names); auto *st = (SamplerState *)s->sampler(&p.e, p.names); many("new sampler", st, 1); sampler(*st); }
            else { const U name = p.samplers[below((U)p.samplers.size())]; p.told("delete sampler", s->sampler_delete(&p.e, name)); put("there %d\n", s->sampler(&p.e, name) != nullptr); } }
        else if (what < 20) { const U t = one_in(20) ? 777777 : p.some(!one_in(20))->name, m = one_in(2) || p.samplers.empty() ? 0 : p.samplers[below((U)p.samplers.size())]; const uint64_t h = s->handle(&p.e, t, m); p.told("handle", h); ++(h ? handles_made : handles_refused);
            const uint64_t of = one_in(3) ? below((U)s->handle_count(&p.e) + 2) : h; p.told("resident", s->handle_resident(&p.e, of, !one_in(4))); }
        else if (what == 20) { Texture &t = *p.fresh(0x8C2A); t.internal = one_in(20) ? 7 : pick(INTERNAL); t.buffer_offset = 16 * below(40); t.buffer_size = one_in(2) ? 0 : below(3000); for (int k = 0; k < 2; ++k) { VkBufferView v = s->texture_texels(&p.e, &t, (VkBuffer)(uintptr_t)0xb00, 1000 + below(100000), 3 + k); p.told("texels", id(v)); texels_made += v != VK_NULL_HANDLE; } p.state(t); if (one_in(3)) { s->texture_drop_texels(&p.e, &t); s->texture_drop_texels(&p.e, &t); p.state(t); } }
        else if (what == 21) { auto *t = (Texture *)s->texture_dummy(&p.e, below(4), one_in(2), one_in(2), below(4)); p.told("dummy", t != nullptr); if (t) { ++dummies_made; p.state(*t); } }
        else p.turn();
        fail_at = 0;
    }
    begin_result = submit_result = VK_SUCCESS; TextureHandle h; for (uint64_t k = 0; s->handle_at(&p.e, k, &h); ++k) say("handle", h.texture, h.sampler, h.resident, h.live);
    return p.end(); }

/* ---- shaders and programs */
struct Source { std::string name; int stage; std::string text; };
static std::vector<Source> pool; static bool of_the_game;
static uint64_t compiled, not_compiled, linked, not_linked, uniforms_set, uniforms_changed, pipelines_made, pipelines_found, pipelines_none, whole_inputs, programs_deleted, written_down, rewrites;
static const U SHADER_TYPES[] = {0x8B31, 0x8E88, 0x8E87, 0x8DD9, 0x8B30, 0x91B9};
static std::string programs(const Side *s, uint64_t seed) {
    namespace fs = std::filesystem; Pictures p(s, seed); GLExec &e = p.e; Device &d = p.d; std::vector<U> shaders, all;
    d.props.limits.maxDescriptorSetUniformBuffersDynamic = pick<U>({2u, 8u, 15u, 72u}); d.props.limits.maxDescriptorSetStorageBuffersDynamic = pick<U>({1u, 8u, 16u}); d.f10.depthClamp = one_in(2); d.f10.depthBounds = one_in(2);
    d.has_eds3 = one_in(2); d.float_atomic_add = one_in(2); d.has_atomic_float = one_in(2); const int rules = (int)below(4); const U REWRITES[] = {0, 1 | 2 | 32, 1 | 2 | 4 | 16 | 32, 2};
    const std::string cache = dir + "/programs-" + (s == compare_side_cxx() ? "cxx" : "rust"), failed = dir + "/failed-pipelines";
    s->translation(cache.c_str(), !d.float_atomic_add && one_in(2), one_in(4), (int)below(2), (int)REWRITES[rules]);
    set("FGO_SHADER_CACHE", one_in(6) ? "" : (dir + "/cache").c_str()); set("FGO_VK_TRACE_PIPELINES", one_in(4) ? "1" : ""); fs::create_directories(dir + "/cache"); fs::remove_all(failed);
    s->programs_init(&e); e.pipeline_cache = one_in(3) ? VK_NULL_HANDLE : (VkPipelineCache)(uintptr_t)0xcace;
    auto told = [&](const char *what, uint64_t r) { auto &t = e.stats; put("%s: %llx; stages %llu %llu %llu %llu programs %llu %llu %llu pipelines %llu %llu refused %d\n", what, (unsigned long long)r, (unsigned long long)t.stages_submitted, (unsigned long long)t.stages_compiled, (unsigned long long)t.stages_failed,
        (unsigned long long)t.shader_translations, (unsigned long long)t.programs_submitted, (unsigned long long)t.programs_linked, (unsigned long long)t.programs_failed, (unsigned long long)t.pipelines, (unsigned long long)e.pipelines_created, e.prep_driver_refused); e.prep_driver_refused = false; frame_forget(&e); };
    auto words = [&](const char *what, const Span<char> &t) { put("%s %zu: %.*s\n", what, t.size(), (int)std::min<size_t>(t.size(), 900), t.data ? t.data : ""); };
    auto show = [&](const Program &q) {
        say("program", q.name, q.linked, q.validated, q.uniform_count, q.generation, q.attached.size(), q.draws, q.temporal_role); words(" log", q.log); for (const Shader *a : q.attached) say(" has", a->name, a->type, a->compiled);
        say(" layouts", q.set_layout[0], q.set_layout[1], q.set_layout[2], q.set_layout[3], q.layout); say(" does", q.compute, q.uses_bindless, q.uses_draw_id, q.writes_clip, q.vertex_inputs, q.push_stages);
        if (!q.linked && q.log.empty()) return;
        many(" uniform blocks", q.ubo_bindings.empty() ? nullptr : q.ubo_bindings.data, q.ubo_bindings.size()); many(" loose", q.default_stages.empty() ? nullptr : q.default_stages.data, q.default_stages.size()); many(" storage blocks", q.ssbo_bindings.empty() ? nullptr : q.ssbo_bindings.data, q.ssbo_bindings.size()); many(" sizes", q.ubo_size, MAX_UBO_BINDINGS);
        for (auto &u : q.units) say(" unit", u.binding, u.kind, u.dim, u.arrayed, u.shadow, u.base, u.count);
        for (int k = 0; k < ST_COUNT; ++k) if (q.block_size[k]) { say(" block", k, q.block_size[k], q.block_dirty[k]); many(" values", q.block[k], q.block_size[k]); } else say(" no block", q.block[k], q.block_dirty[k]);
        many(" inputs", q.input_base, 32); many(" heads", q.input_head, 32); many(" spans", q.input_span, 32); };
    auto compile = [&](Shader *t, const Source &from) { s->shader_source(&e, t, from.text); told("compile", s->shader_compile(&e, t)); say(" compiled", t->compiled, t->source.size(), hash(t->source.data, t->source.size())); words(" log", t->log); ++(t->compiled ? compiled : not_compiled); };
    auto shader = [&](const Source &from) { const U name = ++p.names; auto *t = (Shader *)s->shader_create(&e, name, SHADER_TYPES[from.stage]); put("same %d\n", t == s->shader(&e, name)); if (!one_in(40)) compile(t, from); return t; };
    auto of_stage = [&](int stage) -> const Source & { for (;;) { const Source &x = pool[below((U)pool.size())]; if (x.stage == stage) return x; } };
    auto named = [&](const char *name) -> const Source & { for (auto &x : pool) if (x.name == name) return x; return of_stage(0); };
    auto link = [&](Program *q) { told("link", s->program_link(&e, q)); show(*q); ++(q->linked ? linked : not_linked); if (q->linked) for (const char *n : UNIFORM_NAMES) { UniformDest at{}; U count = 0; const int32_t l = s->uniform_location(q, n); if (l != -1) put(" %s at %d\n", n, l); if (s->uniform_place(q, n, &at, &count)) { many(" place", &at, 1); say(" count", count); } } };
    auto some = [&](bool ready) -> Program * { for (int k = 0; k < 9 && !all.empty(); ++k) { auto *q = (Program *)s->program(&e, all[below((U)all.size())]); if (q && (q->linked || !ready)) return q; } return nullptr; };
    std::vector<uint32_t> values(65536 * 4);
    for (int n = 0; n < (of_the_game ? 120 : 260); ++n) {
        if (one_in(25)) fail_at = creations + 1 + (int)below(3);
        const U what = below(20);
        if (what < 4) { const U name = ++p.names; all.push_back(name); auto *q = (Program *)s->program_create(&e, name); put("same %d\n", q == s->program(&e, name));
            const U kind = of_the_game ? below(3) : below(12); std::vector<Shader *> parts; auto with = [&](const Source &x) { parts.push_back(shader(x)); };
            if (!of_the_game && kind == 3) { with(named("lit vertex")); with(named("lit fragment")); } else if (!of_the_game && kind == 4) { with(named("texcoord vertex")); with(named("texcoord fragment")); }
            else if (!of_the_game && kind == 5) { with(named("plain vertex")); with(named("plain fragment")); } else if (kind == 6) { with(of_stage(0)); if (!one_in(6)) with(of_stage(1)); if (!one_in(6)) with(of_stage(2)); with(of_stage(4)); }
            else if (kind == 7) { with(of_stage(0)); with(of_stage(3)); with(of_stage(4)); } else if (kind == 8) with(of_stage(5)); else if (kind == 9 && one_in(3)) { for (U k = 0, c = below(4); k < c; ++k) with(pool[below((U)pool.size())]); }
            else { with(of_stage(0)); with(of_stage(4)); }
            for (Shader *t : parts) { put("attached %d\n", s->program_attach(&e, q, t)); if (one_in(30)) put("again %d\n", s->program_attach(&e, q, t)); if (one_in(2)) put("deleted %d\n", s->shader_delete(&e, t->name)); else shaders.push_back(t->name); }
            const size_t before = text.size(); link(q); if (text.find("stage-interface rewrites", before) != std::string::npos) ++rewrites; }
        else if (what == 4) { Program *q = some(false); if (!q) continue; if (q->attached.size() && one_in(2)) { s->program_detach(&e, q, q->attached[below((U)q->attached.size())]->name); show(*q); } if (!shaders.empty() && one_in(2)) if (auto *t = (Shader *)s->shader(&e, shaders[below((U)shaders.size())])) { if (one_in(3)) compile(t, of_stage((int)below(6))); put("attached %d\n", s->program_attach(&e, q, t)); } link(q); }
        else if (what == 5) { const U name = one_in(8) ? 999999 : all.empty() ? 1 : all[below((U)all.size())]; if (one_in(3)) { const bool r = s->program_delete(&e, name); programs_deleted += r; told("delete", r); put("there %d\n", s->program(&e, name) != nullptr); } }
        else if (what < 12) { Program *q = some(!one_in(20)); if (!q) continue;
            for (int k = 0; k < 12; ++k) { int32_t l = one_in(3) ? (int32_t)below(60) : -1; if (l < 0) for (int g = 0; g < 20 && l < 0; ++g) l = s->uniform_location(q, UNIFORM_NAMES[below(sizeof UNIFORM_NAMES / sizeof *UNIFORM_NAMES)]); if (one_in(40)) l = pick<int32_t>({-1, 65535, 70000});
                const U count = one_in(2) ? 1 : one_in(12) ? 65536 : below(12), comps = 1 + below(4), base = below(3); for (U i = 0; i < std::min(count, 64u) * comps; ++i) { const float f = ((float)below(4000) - 2000) / 7; values[i] = one_in(6) ? 0 : rnd() * 2 + below(2); if (!base) memcpy(&values[i], &f, 4); if (one_in(9) && !base) values[i] = 0x80000000u; }
                s->uniform_set(&e, q, l, count, comps, base, one_in(60) ? nullptr : values.data()); ++uniforms_set; bool dirty = false; for (int g = 0; g < ST_COUNT; ++g) { dirty |= q->block_dirty[g]; if (q->block_size[g]) say(" set", l, count, comps, base, q->block_dirty[g], hash(q->block[g], q->block_size[g])); q->block_dirty[g] = false; } uniforms_changed += dirty; }
            told("uniforms", 0); }
        else if (what < 18) { Program *q = some(!one_in(30)); if (!q || (q->compute && !one_in(4)) || !q->linked) continue;
            const U kind = below(5); GraphicsDesc g; const uint64_t at = rng; rng = kind * 977 + 5 + seed; /* what the key says is what it is */
            g.topology = below(6); g.patch_points = 1 + below(4); g.color_count = below(5); for (U k = 0; k < 8; ++k) { g.colors[k] = pick<VkFormat>({VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_UNDEFINED}); auto &b = g.blend[k]; b.enable = one_in(2);
                auto f = [&] { return pick<U>({0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x308, 0x8001, 0x8002, 0x8003, 0x8004, 0x88F9, 0x88FA, 0x8589, 0x88FB, 7}); }; b.src_rgb = f(); b.dst_rgb = f(); b.src_a = f(); b.dst_a = f(); b.eq_rgb = pick<U>({0x8006, 0x8007, 0x8008, 0x800A, 0x800B}); b.eq_a = pick<U>({0x8006, 0x8007, 0x8008, 0x800A, 0x800B, 3}); b.mask = (uint8_t)below(16); }
            g.depth = one_in(2) ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_UNDEFINED; g.stencil = one_in(3) ? VK_FORMAT_S8_UINT : VK_FORMAT_UNDEFINED; g.alpha_to_coverage = one_in(2); g.depth_clamp = one_in(2); g.polygon_mode = pick<U>({0x1B00, 0x1B01, 0x1B02}); g.clip_mask = one_in(2) ? 0xFF : below(256); g.diag_trivial_fs = one_in(5);
            for (U k = 0; k < 16; ++k) if (q->vertex_inputs >> k & 1) g.attributes.push_back({k, below(4), VK_FORMAT_R32G32B32A32_SFLOAT, 4 * below(9)}); for (U k = 0, c = q->vertex_inputs ? 1 + below(3) : 0; k < c; ++k) g.bindings.push_back({k, 16 * below(3), one_in(2) ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
            if (one_in(3)) { g.int_inputs_unsigned = q->vertex_inputs & rnd(); g.int_inputs_signed = q->vertex_inputs & ~g.int_inputs_unsigned & rnd(); } rng = at; rnd();
            if (one_in(5)) { refusals = 1 + (int)below(2); refusal = pick<VkResult>({VK_ERROR_UNKNOWN, VK_ERROR_UNKNOWN, VK_ERROR_INITIALIZATION_FAILED, VK_ERROR_DEVICE_LOST, VK_ERROR_OUT_OF_HOST_MEMORY}); }
            std::string key((const char *)&q, sizeof q); key.append((const char *)&q->generation, 8); key.append((const char *)&kind, 4); const uint64_t made = e.pipelines_created;
            VkPipeline v = s->pipeline(&e, q, key, &g); told("pipeline", id(v)); pipelines_none += !v; whole_inputs += v && (g.int_inputs_unsigned | g.int_inputs_signed); (e.pipelines_created != made ? pipelines_made : pipelines_found) += v != VK_NULL_HANDLE;
            refusals = 0; if (one_in(2)) { v = s->pipeline(&e, q, key, &g); told("again", id(v)); }
            if (fs::exists(failed)) { std::vector<fs::path> list; for (auto &f : fs::directory_iterator(failed)) list.push_back(f.path()); std::sort(list.begin(), list.end()); for (auto &f : list) { std::ifstream in(f, std::ios::binary); const std::string b(std::istreambuf_iterator<char>(in), {}); put("written %s: %zu %016llx\n", f.filename().string().c_str(), b.size(), (unsigned long long)hash(b.data(), b.size())); if (f.extension() == ".txt") put("%s", b.c_str()); ++written_down; } fs::remove_all(failed); } }
        else if (what == 18) { Program *q = nullptr; for (int k = 0; k < 12 && !(q && q->compute); ++k) q = some(true); if (!q || !q->compute) continue; if (one_in(4)) { refusals = 1; refusal = VK_ERROR_UNKNOWN; } for (int k = 0; k < 2; ++k) { const VkPipeline v = s->compute_pipeline(&e, q); told("compute", id(v)); pipelines_made += v != VK_NULL_HANDLE; refusals = 0; } }
        else { p.turn(); std::vector<void *> list = s->program_list(&e); for (void *q : list) say("listed", ((Program *)q)->name); put("none %d %d\n", s->program(&e, 888888) == nullptr, s->shader(&e, 888888) == nullptr); }
        fail_at = 0;
    }
    s->programs_shutdown(&e); s->programs_shutdown(&e); put("programs %d\n", e.programs != nullptr); set("FGO_SHADER_CACHE", ""); set("FGO_VK_TRACE_PIPELINES", ""); s->translation("", false, false, 0, 0);
    return p.end(); }
/* the owned shaders, or the ones a run of the game recorded (private: only numbers are shown) */
static void programs_compared(const Side *cxx, const Side *rust, const char *game) {
    namespace fs = std::filesystem; char what[200]; for (const char *old : {"/programs-cxx", "/programs-rust"}) fs::remove_all(dir + old);
    if (game) { of_the_game = true; for (auto &f : fs::directory_iterator(game)) for (int k = 0; k < 6; ++k) { char type[8]; snprintf(type, sizeof type, "%04x", SHADER_TYPES[k]); if (f.path().extension() == ".glsl" && !f.path().filename().string().compare(0, 4, type)) { std::ifstream in(f.path(), std::ios::binary); pool.push_back({f.path().filename().string(), k, std::string(std::istreambuf_iterator<char>(in), {})}); } }
        std::sort(pool.begin(), pool.end(), [](const Source &a, const Source &b) { return a.name < b.name; }); }
    else { for (auto &o : OWNED) pool.push_back({o.name, o.stage, o.source}); for (int k = 0; k < 2; ++k) for (auto &o : FOR_PROGRAMS) pool.push_back({o.name, o.stage, o.source}); }
    for (uint64_t seed = 1; seed <= 60; ++seed) { const std::string a = programs(cxx, seed), b = programs(rust, seed); snprintf(what, sizeof what, "programs %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leave something behind\n", what); ++differences; } }
    printf("programs: %llu shaders compiled, %llu refused; %llu linked, %llu refused, %llu with rewrites, %llu deleted; %llu uniforms set, %llu changes\n", (unsigned long long)compiled, (unsigned long long)not_compiled, (unsigned long long)linked, (unsigned long long)not_linked, (unsigned long long)rewrites,
           (unsigned long long)programs_deleted, (unsigned long long)uniforms_set, (unsigned long long)uniforms_changed);
    printf("pipelines: %llu made, %llu found again, %llu none, %llu refusals of the driver, %llu with whole inputs, %llu files written\n", (unsigned long long)pipelines_made, (unsigned long long)pipelines_found, (unsigned long long)pipelines_none, (unsigned long long)pipelines_refused, (unsigned long long)whole_inputs, (unsigned long long)written_down);
}

/* ---- the commands that only change state: anything the game could say, right or wrong */
static uint64_t commands_done, commands_wrong, commands_refused;
/* what each argument is, one letter for each (`argument` below) */
static const struct { const char *name, *what; } COMMANDS[] = {
    {"glGenTextures", "nN"}, {"glCreateTextures", "xnN"}, {"glDeleteTextures", "nT"}, {"glIsTexture", "t"}, {"glTextureSubImage2D", "tJJJZZFGX"}, {"glTextureSubImage3D", "tJJJJZZZFGX"}, {"glCompressedTextureSubImage2D", "tJ00ZZjYX"},
    {"glCompressedTextureSubImage3D", "tJ000ZZZjYX"}, {"glTextureParameteri", "tPW"}, {"glTextureParameterf", "tPf"}, {"glTextureParameterfv", "tPV"}, {"glTextureView", "txtjJZJZ"}, {"glTextureBuffer", "tjw"}, {"glGetTextureSamplerHandleNV", "ts"},
    {"glGetTextureSamplerHandleARB", "ts"}, {"glGetTextureHandleNV", "t"}, {"glGetTextureHandleARB", "t"}, {"glMakeTextureHandleResidentNV", "H"}, {"glMakeTextureHandleResidentARB", "H"}, {"glMakeTextureHandleNonResidentNV", "H"},
    {"glMakeTextureHandleNonResidentARB", "H"}, {"glIsTextureHandleResidentNV", "H"}, {"glIsTextureHandleResidentARB", "H"}, {"glGenSamplers", "nN"}, {"glDeleteSamplers", "nC"}, {"glIsSampler", "s"}, {"glSamplerParameteri", "sPW"},
    {"glSamplerParameterf", "sPf"}, {"glSamplerParameterfv", "sPV"}, {"glBindSampler", "us"}, {"glBindSamplers", "unC"}, {"glActiveTexture", "U"}, {"glBindMultiTextureEXT", "Uxt"}, {"glBindTextures", "unT"}, {"glBindImageTexture", "itJbJww"},
    {"glCreateShader", "E"}, {"glShaderSource", "h#S*"}, {"glCompileShader", "h"}, {"glGetShaderiv", "hdI"}, {"glGetShaderInfoLog", "hmLO"}, {"glGetShaderSource", "hmLO"}, {"glDeleteShader", "h"}, {"glIsShader", "h"}, {"glCreateProgram", ""},
    {"glAttachShader", "ph"}, {"glDetachShader", "ph"}, {"glValidateProgram", "p"}, {"glGetProgramiv", "pDI"}, {"glGetProgramInfoLog", "pmLO"}, {"glUseProgram", "p"}, {"glIsProgram", "p"}, {"glGetUniformLocation", "pQ"},
    {"glUniform1fv", "ynv"}, {"glUniform2fv", "ynv"}, {"glUniform3fv", "ynv"}, {"glUniform4fv", "ynv"}, {"glUniform1iv", "ynv"}, {"glUniform2iv", "ynv"}, {"glUniform3iv", "ynv"}, {"glUniform4iv", "ynv"}, {"glUniform1uiv", "ynv"}, {"glUniform2uiv", "ynv"},
    {"glUniform3uiv", "ynv"}, {"glUniform4uiv", "ynv"}, {"glUniform1f", "yf"}, {"glUniform2f", "yff"}, {"glUniform3f", "yfff"}, {"glUniform4f", "yffff"}, {"glUniform1i", "yw"}, {"glUniform2i", "yww"}, {"glUniform3i", "ywww"}, {"glUniform4i", "ywwww"},
    {"glUniform1ui", "yw"}, {"glUniform2ui", "yww"}, {"glUniform3ui", "ywww"}, {"glUniform4ui", "ywwww"}, {"glBindVertexArray", "0"}, {"glVertexArrayAttribFormat", "0izkbw"}, {"glVertexAttribFormat", "izkbw"}, {"glVertexArrayAttribBinding", "0ii"},
    {"glVertexAttribBinding", "ii"}, {"glVertexArrayVertexBuffer", "0iwar"}, {"glBindVertexBuffer", "iwar"}, {"glEnableVertexArrayAttrib", "0i"}, {"glDisableVertexArrayAttrib", "0i"}, {"glVertexAttribPointer", "izkbra"}, {"glVertexAttribIPointer", "izkra"},
    {"glVertexAttribFormatNV", "izkbr"}, {"glEnableVertexArrayEXT", "0o"}, {"glDisableVertexArrayEXT", "0o"}, {"glEnableClientState", "o"}, {"glDisableClientState", "o"}, {"glBufferAddressRangeNV", "Aiaa"}, {"glBindBufferRange", "Biwaa"},
    {"glBindBufferBase", "Biw"}, {"glBindBuffer", "Bw"}, {"glEnable", "c"}, {"glDisable", "c"}, {"glEnablei", "ce"}, {"glDisablei", "ce"}, {"glViewport", "wwww"}, {"glScissor", "wwww"}, {"glDepthFunc", "l"}, {"glDepthMask", "b"}, {"glColorMask", "bbbb"},
    {"glColorMaski", "ibbbb"}, {"glBlendFuncSeparate", "llll"}, {"glBlendEquation", "l"}, {"glBlendEquationSeparate", "ll"}, {"glStencilFunc", "lww"}, {"glStencilFuncSeparate", "glww"}, {"glStencilOp", "lll"}, {"glStencilOpSeparate", "glll"},
    {"glStencilMaskSeparate", "gw"}, {"glCullFace", "g"}, {"glFrontFace", "l"}, {"glPolygonMode", "gM"}, {"glLineWidth", "f"}, {"glClipControl", "Rl"}, {"glPixelStorei", "qK"}, {"glDepthBoundsEXT", "FF"}, {"glClearColor", "ffff"}, {"glClearDepthf", "f"},
    {"glClearStencil", "w"}, {"glPointParameterf", "l"}, {"glPointParameteri", "l"}, {"glPointParameterfv", "l"}, {"glPointParameteriv", "l"}, {"glGetError", ""}, {"glPushDebugGroup", "ww"}, {"glPopDebugGroup", ""}};
static std::string commands(const Side *s, uint64_t seed) {
    Pictures p(s, seed); GLExec &e = p.e; Device &d = p.d; const State first; d.f10.fillModeNonSolid = one_in(2); s->translation("", false, false, 0, 0); s->programs_init(&e); s->state_open(&e);
    std::vector<U> shaders, all; std::vector<uint32_t> names(64), floats(64), lengths(8); std::vector<int32_t> value(4); std::vector<char> written(2000); std::vector<const char *> texts(8); std::vector<std::string> kept(8);
    auto one_of = [&](const std::vector<U> &from) { return one_in(12) || from.empty() ? pick<U>({0u, 0u, 999999u}) : from[below((U)from.size())]; };
    auto real = [&] { return one_in(6) ? pick<float>({0.0f, -0.0f, 1.0f, NAN, INFINITY, 1e30f, -1.0f, -5e9f}) : ((float)below(4000) - 2000) / 37; };
    auto show = [&](const State &g) {
        say("state", g.program, g.draw_fb, g.read_fb, g.vao, g.array_buffer, g.element_buffer, g.indirect_buffer, g.active_unit, e.active_program ? e.active_program->name : 0, e.active_program_name, e.next_name); many(" units", &g.unit_tex, 1); many(" samplers", &g.unit_sampler, 1);
        for (auto &u : g.image_units) say(" image", u.texture, u.level, u.layered, u.layer, u.access, u.format); for (int k = 0; k < 16; ++k) { say(" block", g.ubo[k].buffer, g.ubo[k].offset, g.ubo[k].size, g.ubo_address[k].address, g.ubo_address[k].length, g.ssbo[k].buffer, g.ssbo[k].offset, g.ssbo[k].size);
            const VertexAttrib &t = g.attrib[k]; const VertexBinding &b = g.binding[k]; say(" vertex", t.enabled, t.normalized, t.integer, t.longs, t.size, t.type, t.relative, t.binding, b.buffer, b.offset, b.stride, b.divisor, b.address, b.length); }
        say(" by address", g.attrib_unified, g.element_unified, g.ubo_unified, g.element_address.address, g.element_address.length);
        say(" fixed", g.depth_test, g.depth_write, g.cull, g.scissor_test, g.stencil_test, g.restart_fixed, g.restart, g.discard, g.alpha_to_coverage, g.depth_clamp, g.polygon_offset, g.sample_shading, g.depth_bounds_test, g.clip_mask, g.depth_func, g.cull_mode, g.front_face, g.polygon_mode);
        for (auto &b : g.blend) say(" blend", b.enable, b.src_rgb, b.dst_rgb, b.src_a, b.dst_a, b.eq_rgb, b.eq_a, b.mask); many(" blend color", g.blend_color, 4); many(" stencil", g.stencil, 2); many(" viewport", g.viewport, 4); many(" scissor", g.scissor, 4);
        say(" rest", g.depth_range[0], g.depth_range[1], g.line_width, g.clip_origin, g.clip_depth, g.clear_color[0], g.clear_color[1], g.clear_color[2], g.clear_color[3], g.clear_depth, g.clear_stencil, g.unpack_alignment, g.unpack_row_length, g.unpack_skip_rows, g.unpack_skip_pixels, g.unpack_image_height, g.pack_alignment, g.depth_bounds[0], g.depth_bounds[1]); };
    show(e.s);
    static const size_t COUNT = sizeof COMMANDS / sizeof *COMMANDS;
    for (int n = 0; n < 2500; ++n) {
        const U other = below(30);
        if (other == 0) { Texture *t = p.get(one_of(p.all)); if (t) p.told("storage", s->texture_storage(&e, t, 1 + below(3), pick(INTERNAL), 1 + below(60), 1 + below(60), 1 + below(5))); continue; }
        if (other == 1) { auto *q = (Program *)s->program(&e, one_of(all)); if (q) { s->program_link(&e, q); put("linked %d\n", q->linked); } continue; }
        if (other == 2) { p.turn(); continue; }
        if (other == 3) { for (int k = 0; k < 2; ++k) { fgo_stream_args a{}; uint64_t r = 0; a.i[0] = SHADER_TYPES[k ? 4 : 0]; s->command("glCreateShader")(&e, &a, &r); shaders.push_back((U)r); } }
        const auto &c = COMMANDS[(size_t)(n < (int)COUNT ? n : (int)below((U)COUNT))]; const std::string is = c.name; fgo_stream_args a; for (auto &v : a.i) v = 0xdddddddd00000000ull | rnd(); for (auto &v : a.x) v = 0xeeeeeeee00000000ull | rnd();
        const int comps = is.compare(0, 9, "glUniform") ? 1 : is[9] - '0'; const bool doubles = is == "glDepthBoundsEXT"; const U number = one_in(15) ? (U)-1 : one_in(9) ? 0 : 1 + below(12); U touched = 0, asked = 0; std::vector<U> *born = nullptr;
        std::fill(names.begin(), names.end(), 0xabababab); std::fill(value.begin(), value.end(), -77); std::fill(written.begin(), written.end(), '?'); float whole[4]; for (float &f : whole) f = real(); static float list[4]; memcpy(list, whole, 16);
        auto set32 = [&](int at, U v) { a.i[at] = (a.i[at] & ~0xffffffffull) | v; }; auto pointer = [&](int at, const void *v) { a.i[at] = one_in(40) ? 0 : (uint64_t)(uintptr_t)v; };
        auto listed = [&](int at, const std::vector<U> &from) { for (U &x : names) x = one_of(from); pointer(at, names.data()); };
        if (is == "glGenTextures" || is == "glCreateTextures") born = &p.all; else if (is == "glGenSamplers") born = &p.samplers; else if (is == "glCreateShader") born = &shaders; else if (is == "glCreateProgram") born = &all;
        for (int at = 0; c.what[at]; ++at) switch (c.what[at]) {
            case 'n': set32(at, number); break; case 'N': pointer(at, names.data()); break; case 'T': listed(at, p.all); break; case 'C': listed(at, p.samplers); break;
            case 't': { const U v = one_of(p.all); if (!touched) touched = v; set32(at, v); break; } case 's': set32(at, asked = one_of(p.samplers)); break; case 'h': set32(at, one_of(shaders)); break; case 'p': set32(at, one_of(all)); break;
            case 'x': set32(at, one_in(10) ? 0 : pick(TARGETS)); break; case 'J': set32(at, one_in(12) ? 4 : below(3)); break; case '0': set32(at, one_in(15) ? 5 : 0); break; case 'Z': set32(at, 1 + below(16)); break;
            case 'F': if (doubles) { const double v = whole[at]; memcpy(&a.x[at], &v, 8); } else set32(at, one_in(2) ? 0x1908 : pick(LAYOUTS)); break; case 'G': set32(at, one_in(2) ? 0x1401 : pick(TYPES)); break; case 'X': pointer(at, p.pixels.data() + 16 * below(500)); break;
            case 'j': set32(at, pick(INTERNAL)); break; case 'Y': set32(at, one_in(4) ? 9 : 0); break; case 'W': set32(at, one_in(3) ? below(8) : one_in(3) ? rnd() : pick<U>({0x2600, 0x2601, 0x2700, 0x2703, 0x2901, 0x812F, 0x812D, 0x1901, 0x1902, 0x1903, 0x1906, 0x884E})); break;
            case 'P': set32(at, one_in(20) ? rnd() : pick<U>({0x2800, 0x2801, 0x2802, 0x2803, 0x8072, 0x813A, 0x813B, 0x813C, 0x813D, 0x8501, 0x84FE, 0x884C, 0x884D, 0x1004, 0x8E42, 0x8E43, 0x8E44, 0x8E45, 0x90EA})); break;
            case 'f': { U v; const float f = real(); memcpy(&v, &f, 4); if (at < 4) a.x[at] = (a.x[at] & ~0xffffffffull) | v; else set32(at, v); break; } case 'V': pointer(at, list); break; case 'H': a.i[at] = one_in(20) ? rnd() : below((U)s->handle_count(&e) + 2); break;
            case 'u': set32(at, one_in(20) ? rnd() : below(66)); break; case 'U': set32(at, one_in(20) ? rnd() : 0x84C0 + below(66)); break; case 'i': set32(at, one_in(20) ? rnd() : below(17)); break; case 'b': set32(at, one_in(2) ? 0 : 1 + below(300)); break;
            case 'w': set32(at, one_in(3) ? below(9) : rnd()); break; case 'a': a.i[at] = one_in(3) ? 0 : (uint64_t)rnd() << 13; break; case 'e': set32(at, one_in(9) ? (U)-1 : below(10)); break;
            case 'E': set32(at, pick(SHADER_TYPES)); break; case '#': set32(at, one_in(9) ? (U)-1 : below(4)); break; case '*': pointer(at, one_in(2) ? nullptr : lengths.data()); break;
            case 'S': { const Source &from = pool[below((U)pool.size())]; const U parts = std::max(1u, std::min(a.i[1] & 0x80000000u ? 0u : (U)a.i[1], 3u)); for (U k = 0; k < parts; ++k) { const size_t b = from.text.size() * k / parts, f = from.text.size() * (k + 1) / parts; kept[k] = from.text.substr(b, f - b); texts[k] = kept[k].c_str(); lengths[k] = one_in(3) ? (U)-1 : (U)kept[k].size(); } if (one_in(12)) texts[below(3)] = nullptr; for (U k = parts; k < 4; ++k) { texts[k] = "//"; lengths[k] = 2; } pointer(at, texts.data()); break; }
            case 'd': set32(at, pick<U>({0x8B81, 0x8B84, 0x8B4F, 0x8B80, 0x8B88, 1})); break; case 'D': set32(at, pick<U>({0x8B82, 0x8B83, 0x8B84, 0x8B85, 0x8B86, 0x8B80, 1})); break; case 'I': case 'L': pointer(at, value.data()); break;
            case 'm': set32(at, one_in(9) ? (U)-1 : below(1500)); break; case 'O': pointer(at, written.data()); break; case 'Q': pointer(at, UNIFORM_NAMES[below(sizeof UNIFORM_NAMES / sizeof *UNIFORM_NAMES)]); break;
            case 'y': { U l = below(40); if (e.active_program && e.active_program->linked && !one_in(3)) l = (U)s->uniform_location(e.active_program, UNIFORM_NAMES[below(sizeof UNIFORM_NAMES / sizeof *UNIFORM_NAMES)]); set32(at, l); break; }
            case 'v': for (int k = 0; k < 12 * comps; ++k) { const float f = real(); if (one_in(2)) floats[k] = rnd() * 2 + below(2); else memcpy(&floats[k], &f, 4); if (is.find("fv") != std::string::npos && one_in(2)) memcpy(&floats[k], &f, 4); } pointer(at, floats.data()); break;
            case 'z': set32(at, 1 + below(4)); break; case 'k': set32(at, pick<U>({0x1400, 0x1401, 0x1402, 0x1403, 0x1404, 0x1405, 0x1406, 0x140B, 0x8368})); break; case 'r': set32(at, one_in(3) ? 0 : 4 * below(30)); break;
            case 'o': set32(at, pick<U>({0x8F1E, 0x8F1F, 0x936E, 0x8F40, 0x8074})); break; case 'A': set32(at, pick<U>({0x8F20, 0x8F29, 0x936F, 0x8F21})); break; case 'B': set32(at, pick<U>({0x8892, 0x8893, 0x8F3F, 0x8A11, 0x90D2, 0x88EC})); break;
            case 'c': set32(at, one_in(12) ? rnd() : one_in(4) ? 0x3000 + below(9) : pick<U>({0x0BE2, 0x0BE2, 0x0B71, 0x0B44, 0x0C11, 0x0B90, 0x0BD0, 0x809D, 0x809E, 0x884F, 0x8C89, 0x8D69, 0x8F9D, 0x864F, 0x8037, 0x8642, 0x8DB9, 0x0B20, 0x0B41, 0x8C36, 0x8890, 0x92E0, 0x8242})); break;
            case 'g': set32(at, pick<U>({0x0404, 0x0405, 0x0408, 0x0407})); break; case 'l': set32(at, one_in(3) ? rnd() : 0x0200 + below(8)); break; case 'M': set32(at, 0x1B00 + below(3)); break; case 'R': set32(at, 0x8CA1 + one_in(5)); break;
            case 'q': set32(at, pick<U>({0x0CF5, 0x0CF2, 0x0CF3, 0x0CF4, 0x806E, 0x0D05, 0x0CF6})); break; case 'K': set32(at, (U)a.i[0] == 0x0CF5 ? pick<U>({1, 1, 2, 4, 8, 0, (U)-1}) : below(9)); break;
            default: put("letter %c\n", c.what[at]); ++differences; }
        const Command run = s->command(c.name); if (!run) { put("%s is not there\n", c.name); ++differences; continue; }
        uint64_t r = 0; const U status = run(&e, &a, &r); ++commands_done; commands_wrong += e.error != 0; commands_refused += status != 0;
        if (born == &shaders || born == &all) born->push_back((U)r); else if (born) for (U k = 0; k < names.size() && names[k] != 0xabababab; ++k) { born->push_back(names[k]); p.names = names[k]; }
        put("%s %u %llx error %x; textures %llu ranges %llu %llu\n", c.name, status, (unsigned long long)r, e.error, (unsigned long long)e.stats.textures, (unsigned long long)e.stats.ranges_bound, (unsigned long long)e.stats.ranges_cleared); if (!one_in(4)) e.error = 0; frame_forget(&e);
        many(" names", names.data(), names.size()); many(" values", value.data(), value.size()); many(" text", written.data(), written.size());
        if (touched) if (Texture *t = p.get(touched)) p.state(*t); if (asked) if (auto *t = (SamplerState *)s->sampler(&e, asked)) many(" sampler", t, 1);
        if (Program *q = e.active_program) { say(" program", q->name, q->linked, q->validated, q->attached.size()); for (int k = 0; k < ST_COUNT; ++k) if (q->block_size[k]) say(" block", k, q->block_dirty[k], hash(q->block[k], q->block_size[k])); }
        if (one_in(6)) show(e.s);
    }
    show(e.s); say("nothing", s->command("glNothing") == nullptr, s->command("") == nullptr, s->command("glClear") == nullptr); (void)first; e.active_program = nullptr; s->state_close(&e); s->programs_shutdown(&e); return p.end(); }

/* `present_compare <dir> time`: nanoseconds of an upload of 256 bytes, chunks turning over included */
static double ring_time(const Side *s) {
    Device d; setup(d); unread = true; s->ring_start(&d); const int rounds = 400, uploads = 50000; uint64_t sum = 0; const uint64_t a = fgo_host_ticks();
    for (int r = 0; r < rounds; ++r) { for (int n = 0; n < uploads; ++n) { VkBuffer b; uint64_t o; void *m; s->ring_alloc(&d, 256, 256, &b, &o, &m); sum += o; }
        s->cmd(&d); s->submit(&d, VK_NULL_HANDLE, VK_NULL_HANDLE); signaled = d.serial; }
    const double t = fgo_host_seconds(a, fgo_host_ticks()) * 1e9 / (rounds * (double)uploads); if (sum == 1) puts(""); unread = false; return t; }
static const Backend BACKEND = {
    [](void *d) { vk_end_rendering((Device *)d); },
    [](void *d, VkPipelineStageFlags2 a, VkAccessFlags2 b, VkPipelineStageFlags2 c, VkAccessFlags2 e) { vk_barrier((Device *)d, a, b, c, e); },
    [](void *d, U b, VkMemoryPropertyFlags r, VkMemoryPropertyFlags p) { return vk_memory_type((Device *)d, b, r, p); },
    [](void *d, U pool, const VkMemoryRequirements *r, int t, void *out, bool a) { return vk_allocate((Device *)d, pool, *r, t, (Allocation *)out, a); }, [](void *d, void *a) { vk_free((Device *)d, *(Allocation *)a); },
    [](const std::vector<VkExtensionProperties> &have, std::vector<const char *> &enable) { vk_upscale_device_extensions(have, enable); }, [](void *d, VkResult r, const char *op) { return (uint32_t)vk_result((Device *)d, r, op); }, [](void *d, U w, U h) { vk_swapchain_made((Device *)d, w, h); },
    [](void *e, const char *reason, const char *t) { gl_note((GLExec *)e, reason, "%s", t); }, [](void *e, const char *what) { return (uint32_t)gl_fail((GLExec *)e, what); }};
const Backend *compare_backend() { return &BACKEND; }

/* A test of its own: it runs beside the rest. */
static void streams_compared(const Side *cxx, const Side *rust) {
    char what[200];
    uint64_t streamed = 0;
    for (uint64_t seed = 1; seed <= 40; ++seed) { const std::string a = stream(cxx, seed), b = stream(rust, seed); streamed += commands_run; snprintf(what, sizeof what, "stream %llu", (unsigned long long)seed); compare(a, b, what); }
    printf("stream: %llu commands executed, %llu queued by both, %llu waits for room\n", (unsigned long long)streamed, (unsigned long long)queued, (unsigned long long)ring_waits);
    printf("the direct lane: %llu commands of four arguments, %llu of eight\n", (unsigned long long)lanes[0], (unsigned long long)lanes[1]);
    if (streamed < 50000 || ring_waits < 20 || lanes[0] < 2000 || lanes[1] < 1000) { puts("the stream was not tried enough"); ++differences; }
}

int main(int argc, char **argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); dir = argc > 1 ? argv[1] : ".";
#ifdef _WIN32
    if (argc > 2 && !strcmp(argv[2], "gpus")) return real_gpus(compare_side_cxx(), compare_side_rust());
#endif
    if (argc > 2 && !strcmp(argv[2], "stream")) { streams_compared(compare_side_cxx(), compare_side_rust()); printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0; }
    if (argc > 3 && !strcmp(argv[2], "programs")) { programs_compared(compare_side_cxx(), compare_side_rust(), argv[3]); printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0; }
    if (argc > 2) { for (int n = 0; n < 5; ++n) { const double a = ring_time(compare_side_cxx()), b = ring_time(compare_side_rust()); printf("upload: C++ %.2f ns, Rust %.2f ns\n", a, b); } return 0; }
    size_t names = 0;
#define NAME(n) { const char *r = fgo_vk_function_name(offsetof(Funcs, n) / sizeof(void *)); if (!r || strcmp(r, #n)) { printf("the function table is not the same at %s: %s\n", #n, r ? r : "nothing"); ++differences; } ++names; }
    NAME(GetInstanceProcAddr) NAME(CreateInstance) NAME(EnumerateInstanceExtensionProperties) FGO_VK_INSTANCE_FUNCTIONS(NAME) FGO_VK_DEVICE_FUNCTIONS(NAME)
    NAME(CmdSetColorBlendEnableEXT) NAME(CmdSetColorBlendEquationEXT) NAME(CmdSetColorWriteMaskEXT)
    if (names != sizeof(Funcs) / sizeof(void *) || fgo_vk_function_name(names)) { puts("the function table has another length"); ++differences; }
    const Side *cxx = compare_side_cxx(), *rust = compare_side_rust(); char what[200]; uint64_t recorded = 0;
    for (uint64_t seed = 1; seed <= 90; ++seed) { const std::string a = record(cxx, seed), b = record(rust, seed); recorded += calls; snprintf(what, sizeof what, "recorder %llu", (unsigned long long)seed); compare(a, b, what); }
    for (uint64_t seed = 1; seed <= 60; ++seed) { const std::string a = ring(cxx, seed), b = ring(rust, seed); snprintf(what, sizeof what, "ring %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leaves something behind\n", what); ++differences; } }
    printf("ring: %llu places, %llu refused, %llu chunks at most\n", (unsigned long long)ring_places, (unsigned long long)ring_exhausted, (unsigned long long)ring_most);
    if (ring_places < 200000 || ring_exhausted < 20 || ring_most != Ring::MOST) { puts("the ring was not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 120; ++seed) { const std::string a = submissions(cxx, seed), b = submissions(rust, seed); snprintf(what, sizeof what, "submissions %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("left behind: 0\n") == std::string::npos) { printf("%s leave something behind\n", what); ++differences; } }
    printf("submissions: %llu, %llu refused, %llu waits (%llu too long), %llu put off, %llu spans taken, %llu kept at most\n", (unsigned long long)submitted, (unsigned long long)refused, (unsigned long long)waited, (unsigned long long)late_waits,
           (unsigned long long)put_off, (unsigned long long)spans_taken, (unsigned long long)spans_most);
    if (submitted < 20000 || refused < 100 || waited < 2000 || late_waits < 100 || put_off < 20000 || spans_taken < 1000 || spans_most < 256) { puts("the submissions were not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 60; ++seed) { const std::string a = guest_buffers(cxx, seed), b = guest_buffers(rust, seed); snprintf(what, sizeof what, "buffers %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leave something behind\n", what); ++differences; } }
    printf("buffers: %llu calls, %llu refused, %llu bytes read back\n", (unsigned long long)buffer_calls, (unsigned long long)buffer_refusals, (unsigned long long)buffer_bytes);
    if (buffers_wrong) { printf("%llu buffers do not hold what they must\n", (unsigned long long)buffers_wrong); ++differences; }
    if (buffer_calls < 80000 || buffer_refusals < 2000 || buffer_bytes < 1000000) { puts("the buffers were not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 63; ++seed) { const bool every = seed <= 3; const std::string a = every ? conversions(cxx, seed) : images(cxx, seed), b = every ? conversions(rust, seed) : images(rust, seed); snprintf(what, sizeof what, "images %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leave something behind\n", what); ++differences; } }
    for (int fail = 1; fail < 24; ++fail) { const uint64_t before = failures_seen; auto run = [&](const Side *s) { Pictures p(s, 5, fail); return p.end(); }; const std::string a = run(cxx), b = run(rust); if (failures_seen == before) break; snprintf(what, sizeof what, "objects without creation %d", fail); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s: something is left behind\n", what); ++differences; } }
    printf("images: %llu made, %llu refused; %llu uploads of %llu bytes, %llu refused; %llu views, %llu samplers\n", (unsigned long long)images_made, (unsigned long long)images_refused, (unsigned long long)uploads_done, (unsigned long long)texels_staged, (unsigned long long)uploads_refused,
           (unsigned long long)views_made, (unsigned long long)samplers_made);
    printf("objects: %llu textures of others, %llu deleted, %llu texel views, %llu handles, %llu refused, %llu stand-ins, %llu beginnings that fail\n", (unsigned long long)textures_shown, (unsigned long long)textures_deleted, (unsigned long long)texels_made, (unsigned long long)handles_made,
           (unsigned long long)handles_refused, (unsigned long long)dummies_made, (unsigned long long)inits_failed);
    if (images_made < 10000 || images_refused < 1000 || uploads_done < 6000 || texels_staged < 8000000 || uploads_refused < 10000 || views_made < 10000 || samplers_made < 4000) { puts("the images were not tried enough"); ++differences; }
    if (textures_shown < 2000 || textures_deleted < 2000 || texels_made < 2000 || handles_made < 5000 || handles_refused < 500 || dummies_made < 1000 || inits_failed < 20) { puts("the objects were not tried enough"); ++differences; }
    FILE *notes = freopen((dir + "/display.txt").c_str(), "w", stderr); (void)notes; /* a line for each swapchain, and for some shaders */
    programs_compared(cxx, rust, nullptr);
    if (compiled < 10000 || not_compiled < 1000 || linked < 3000 || not_linked < 3000 || rewrites < 100 || programs_deleted < 200 || uniforms_changed < 20000 || pipelines_made < 4000 || pipelines_found < 1000 || pipelines_refused < 500 || whole_inputs < 200 || written_down < 1000) { puts("the programs were not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 60; ++seed) { const std::string a = commands(cxx, seed), b = commands(rust, seed); snprintf(what, sizeof what, "commands %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leave something behind\n", what); ++differences; } }
    printf("commands: %llu, %llu wrong, %llu refused\n", (unsigned long long)commands_done, (unsigned long long)commands_wrong, (unsigned long long)commands_refused);
    if (commands_done < 200000 || commands_wrong < 20000 || commands_refused < 3000) { puts("the commands were not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 150; ++seed) { const std::string a = display(cxx, seed), b = display(rust, seed); snprintf(what, sizeof what, "display %llu", (unsigned long long)seed); compare(a, b, what);
        if (b.find("memory in use 0\nleft behind: 0\n") == std::string::npos) { printf("%s leaves something behind\n", what); ++differences; } }
    printf("display: %llu frames shown, %llu hidden, %llu refused, %llu swapchains\n", (unsigned long long)shown_frames, (unsigned long long)hidden_frames, (unsigned long long)refused_frames, (unsigned long long)made_swapchains);
    if (misused) { printf("%llu misuses of fences or semaphores\n", (unsigned long long)misused); ++differences; }
    if (shown_frames < 20000 || hidden_frames < 2000 || refused_frames < 500 || made_swapchains < 3000) { puts("the display was not tried enough"); ++differences; }
    for (uint64_t seed = 1; seed <= 3000; ++seed) { const std::string a = device(cxx, seed), b = device(rust, seed); snprintf(what, sizeof what, "device %llu", (unsigned long long)seed); compare(a, b, what); }
    printf("device: %llu asked of a driver, %llu refused\n", (unsigned long long)devices_made, (unsigned long long)devices_refused);
    if (devices_made < 2000 || devices_refused < 500) { puts("the devices were not tried enough"); ++differences; }
    const Case cases[] = {{{"", "", "", "", ""}}, {{"", "", "", "2,5,9,14", ""}}, {{"bilinear", "", "", "3", ""}}, {{"", "640x360", "1,4,8", "4", ""}}, {{"other", "12x9", "1", "", ""}},
        {{"fsr1", "", "", "", ""}}, {{"fsr1", "800x600", "2,3", "3,x", "0.75"}}, {{"fsr1", "300x100", "2", "", "9"}}};
    for (uint64_t seed = 1; seed <= 24; ++seed) for (size_t c = 0; c < sizeof cases / sizeof *cases; ++c) { if (c >= 5 && seed > 3) continue; /* the FSR shaders take a while to compile */
        const std::string a = present(cxx, seed, cases[c], 0, 40), b = present(rust, seed, cases[c], 0, 40); snprintf(what, sizeof what, "present %llu case %zu", (unsigned long long)seed, c); compare(a, b, what);
        if (b.find("left behind: 0\n") == std::string::npos) { printf("%s leaves objects behind\n", what); ++differences; } }
    /* every creation of a run fails once */
    for (size_t c : {size_t(1), size_t(3), size_t(6)}) for (int fail = 1; fail < 60; ++fail) { const uint64_t before = failures_seen;
        const std::string a = present(cxx, 7, cases[c], fail, 12), b = present(rust, 7, cases[c], fail, 12); if (failures_seen == before) break; snprintf(what, sizeof what, "creation %d fails in case %zu", fail, c); compare(a, b, what);
        if (b.find("left behind: 0\n") == std::string::npos) { printf("%s: objects are left behind\n", what); ++differences; } }
    printf("%zu functions; %llu commands recorded (%llu external), %llu driver calls compared, %llu draws, %llu pictures, %llu failed creations\n", names, (unsigned long long)recorded, (unsigned long long)external_calls.load(),
           (unsigned long long)compared, (unsigned long long)draws, (unsigned long long)files, (unsigned long long)failures_seen);
    if (recorded < 100000 || external_calls < 1000 || draws < 4000 || files < 100 || failures_seen < 60) { puts("not enough was compared"); ++differences; }
    printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0;
}
