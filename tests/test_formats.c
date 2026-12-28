#include "formats.h"
#include <stdio.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"format check line %d\n",__LINE__);return 1; } } while(0)
int main(void)
{
    static const uint32_t ids[]={0,3,5,7,8,9,12,17,19,20,23,25,27,31,33,34,35,36};
    static const uint32_t portable[]={FGO_FORMAT_R8_UNORM,FGO_FORMAT_RG8_UNORM,
        FGO_FORMAT_R16_FLOAT,FGO_FORMAT_RGBA8_UNORM,FGO_FORMAT_RGBA8_SRGB,
        FGO_FORMAT_R32_FLOAT,FGO_FORMAT_RG16_FLOAT,FGO_FORMAT_RGBA16_FLOAT,
        FGO_FORMAT_RGBA32_FLOAT,FGO_FORMAT_BC1_RGB,FGO_FORMAT_BC3_RGBA,
        FGO_FORMAT_BC4_UNORM,FGO_FORMAT_BC5_UNORM,FGO_FORMAT_BC7_RGBA,
        FGO_FORMAT_D24_UNORM,FGO_FORMAT_D24S8,FGO_FORMAT_D32_FLOAT,FGO_FORMAT_D32S8};
    uint32_t i,p=UINT32_MAX,mapped=0;
    CHECK(fgo_observed_format_count(FGO_OBS_TEXTURE)==37);
    CHECK(fgo_observed_format_count(FGO_OBS_VERTEX)==10);
    CHECK(fgo_observed_format_count(FGO_OBS_INDEX)==2);
    CHECK(fgo_observed_format_count(99)==0);
    for(i=0;i<18;i++) {
        CHECK(fgo_map_observed_format(FGO_OBS_TEXTURE,ids[i],&p)==FGO_OK);
        CHECK(p==portable[i]);
    }
    for(i=0;i<37;i++) {
        const fgo_observed_format *e=fgo_observed_format_info(FGO_OBS_TEXTURE,i);
        CHECK(e && e->name && e->category && e->components);
        if(e->portable_format) mapped++;
        else {
            p=UINT32_MAX;
            CHECK(fgo_map_observed_format(FGO_OBS_TEXTURE,i,&p)==FGO_UNAVAILABLE);
            CHECK(p==UINT32_MAX);
        }
    }
    CHECK(mapped==18);
    CHECK(fgo_observed_format_info(FGO_OBS_TEXTURE,19)->bytes_per_block==16);
    CHECK(fgo_observed_format_info(FGO_OBS_TEXTURE,20)->block_width==4);
    CHECK(fgo_observed_format_info(FGO_OBS_TEXTURE,20)->bytes_per_block==8);
    CHECK(fgo_observed_format_info(FGO_OBS_TEXTURE,33)->bytes_per_block==0);
    for(i=0;i<10;i++) {
        const fgo_observed_format *e=fgo_observed_format_info(FGO_OBS_VERTEX,i);
        if(i==2 || i>=6) CHECK(fgo_map_observed_format(FGO_OBS_VERTEX,i,&p)==FGO_OK);
        else CHECK(fgo_map_observed_format(FGO_OBS_VERTEX,i,&p)==FGO_UNAVAILABLE);
        if(i>=6) { CHECK(p==FGO_FORMAT_F32_1+i-6);CHECK(e->bytes_per_block==4*(i-5)); }
    }
    CHECK(fgo_observed_format_info(FGO_OBS_VERTEX,0)->category==FGO_OBS_INTEGER_TO_FLOAT);
    CHECK(fgo_map_observed_format(FGO_OBS_VERTEX,2,&p)==FGO_OK && p==FGO_FORMAT_U8_4_NORM);
    CHECK(fgo_map_observed_format(FGO_OBS_INDEX,0,&p)==FGO_OK && p==FGO_FORMAT_INDEX_U16);
    CHECK(fgo_map_observed_format(FGO_OBS_INDEX,1,&p)==FGO_OK && p==FGO_FORMAT_INDEX_U32);
    CHECK(fgo_observed_format_info(FGO_OBS_INDEX,0)->bytes_per_block==2);
    CHECK(fgo_observed_format_info(FGO_OBS_INDEX,1)->bytes_per_block==4);
    p=UINT32_MAX;
    CHECK(fgo_map_observed_format(FGO_OBS_TEXTURE,37,&p)==FGO_UNAVAILABLE && p==UINT32_MAX);
    CHECK(fgo_map_observed_format(FGO_OBS_INDEX,2,&p)==FGO_UNAVAILABLE);
    CHECK(fgo_map_observed_format(99,0,&p)==FGO_UNAVAILABLE);
    CHECK(fgo_map_observed_format(FGO_OBS_TEXTURE,0,0)==FGO_INVALID);
    puts("PASS: 37/10/2 observed entries, 18/5/2 portable mappings, widths and unsupported IDs");
    return 0;
}
