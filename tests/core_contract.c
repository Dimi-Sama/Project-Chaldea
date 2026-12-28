#include "renderer.h"
#include "movie.h" /* Compile the declared contract; no movie implementation claimed. */
#include <stdio.h>
#define EXPECT(test) do { if (!(test)) { fprintf(stderr,"failed line %d: %s\n",__LINE__,#test); return 1; } } while(0)
static void capture(void *user,uint32_t severity,const char *message) { *(uint32_t *)user = severity; (void)message; }
int main(int argc,char **argv) {
    (void)argc; (void)argv; uint8_t pixel[4]={0}; fgo_image image={1,1,pixel,4};
    EXPECT(fgo_validate_image(&image)==FGO_OK); image.byte_count=3; EXPECT(fgo_validate_image(&image)==FGO_INVALID);
    image=(fgo_image){UINT32_MAX,UINT32_MAX,pixel,0}; EXPECT(fgo_validate_image(&image)==FGO_INVALID);
    image=(fgo_image){0,1,pixel,0}; EXPECT(fgo_validate_image(&image)==FGO_INVALID);
    EXPECT(fgo_validate_image(NULL)==FGO_INVALID);
    uint32_t severity=0; fgo_diagnostics log={capture,&severity}; fgo_log(log,7,"fixture"); EXPECT(severity==7);
    fgo_renderer *r=(fgo_renderer *)1;
    EXPECT(fgo_renderer_create(999,128,128,log,&r)==FGO_UNAVAILABLE); EXPECT(r==NULL);
    EXPECT(fgo_renderer_create(999,0,128,log,&r)==FGO_INVALID);
    EXPECT(fgo_renderer_present(NULL,pixel,4)==FGO_INVALID);
    EXPECT(fgo_renderer_draw_indexed(NULL,1,2,3,4,6)==FGO_INVALID);
    fgo_renderer_destroy(NULL); puts("portable contract checks passed"); return 0;
}
