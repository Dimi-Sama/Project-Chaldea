#include "renderer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void diagnostic(void *user, uint32_t severity, const char *message) {
    (void)user; fprintf(stderr, "[%u] %s\n", severity, message);
}
int main(int argc, char **argv) {
    if (argc != 3 || (strcmp(argv[1], "gl") && strcmp(argv[1], "vk"))) {
        fprintf(stderr, "usage: renderer-001 gl|vk capture.ppm\n"); return 2;
    }
    const uint32_t width = 128, height = 128;
    /* A quad away from image edges, with 2x2 asymmetric nearest-filtered texels.
       This tests indices, UV orientation, both triangles, descriptor binding and clears. */
    const fgo_vertex vertices[] = {{-.75f,-.75f,0,0},{.75f,-.75f,1,0},{.75f,.75f,1,1},{-.75f,.75f,0,1}};
    const uint16_t indices[] = {0,1,2,2,3,0};
    const uint8_t texels[] = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    fgo_image image = {2,2,texels,sizeof(texels)};
    fgo_renderer *r = NULL; fgo_resource v = 0, i = 0, t = 0, s = 0;
    fgo_diagnostics log = {diagnostic, NULL};
    uint8_t *pixels = malloc((size_t)width * height * 4);
    if (!pixels) return 1;
    fgo_status status = fgo_renderer_create(!strcmp(argv[1], "gl") ? FGO_BACKEND_OPENGL : FGO_BACKEND_VULKAN, width,height,log,&r);
    if (!status) status = fgo_renderer_buffer(r,FGO_BUFFER_VERTEX,vertices,sizeof(vertices),&v);
    if (!status) status = fgo_renderer_buffer(r,FGO_BUFFER_INDEX_U16,indices,sizeof(indices),&i);
    if (!status) status = fgo_renderer_texture(r,&image,&t);
    if (!status) status = fgo_renderer_shader(r,FGO_SHADER_TEXTURED_RGBA,&s);
    if (!status) status = fgo_renderer_draw_indexed(r,v,i,t,s,6);
    if (!status) status = fgo_renderer_synchronize(r);
    if (!status) status = fgo_renderer_present(r,pixels,(uint64_t)width*height*4);
    if (!status) status = fgo_write_ppm(argv[2],width,height,pixels);
    fgo_renderer_destroy(r); free(pixels);
    printf("backend=%s status=%u\n",argv[1],status); return status ? 1 : 0;
}
