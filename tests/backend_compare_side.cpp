/* The C++ backend for backend_compare.cpp, compiled with -Dfgovk=fgovk_cxx beside every other C++ file of the renderer.
 * The window and the vendors' upscalers are the test's and the program's, whichever version asks. */
#include "backend_compare.h"
#include "vk_window.h"
#include "vk_upscale.h"
namespace fgovk {
VkWindow *vk_window_make(const char **why) { return (VkWindow *)backend_window(why); }
void vk_upscale_instance_extensions(const std::vector<VkExtensionProperties> &have, std::vector<const char *> &enable) { backend_upscalers()->instance(have, enable); }
void vk_upscale_device_extensions(const std::vector<VkExtensionProperties> &have, std::vector<const char *> &enable) { backend_upscalers()->device(have, enable); }
bool upscale_built(int kind) { return backend_upscalers()->built(kind); }
bool upscale_ffx_runtime_present() { return backend_upscalers()->runtime(); }
const char *upscaler_name(int) { return "none"; }
UpscaleBackend *upscale_create_fsr2(Device *, std::string *) { return nullptr; }
UpscaleBackend *upscale_create_ffx(Device *, std::string *) { return nullptr; }
UpscaleBackend *upscale_create_dlss(Device *, uint32_t, std::string *) { return nullptr; }
extern uint64_t vk_call_counts[5];
}
void backend_name_cxx(void *d, VkObjectType type, uint64_t handle, const char *name) { fgovk::vk_name((fgovk::Device *)d, type, handle, name); }
uint64_t *backend_calls_cxx() { return fgovk::vk_call_counts; }
void backend_track_cxx(void *table, fgo_diagnostics log) { fgovk::Device d; d.log = log; d.fn = *(fgovk::Funcs *)table; fgovk::vk_track_objects(&d); *(fgovk::Funcs *)table = d.fn; }
void backend_report_cxx(fgo_diagnostics log) { fgovk::Device d; d.log = log; fgovk::vk_report_objects(&d); }
