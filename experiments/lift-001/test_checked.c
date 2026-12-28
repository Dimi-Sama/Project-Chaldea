#include "adler32.h"
#include <stdio.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"lift model check line %d\n",__LINE__);return 1; } } while(0)
int main(void)
{
    uint32_t result=UINT32_C(0xABCD1234);
    uint8_t byte=0;
    CHECK(fgoac_lift001_adler32_checked(1,0,1,&result)==FGOAC_LIFT001_WOULD_FAULT);
    CHECK(result==UINT32_C(0xABCD1234));
    CHECK(fgoac_lift001_adler32_checked(1,&byte,1,0)==FGOAC_LIFT001_INVALID_RESULT);
    CHECK(fgoac_lift001_adler32_checked(UINT32_MAX,0,UINT32_MAX,&result)==FGOAC_LIFT001_VALUE);
    CHECK(result==1);
    CHECK(fgoac_lift001_adler32_checked(UINT32_C(0xFFFFFFF0),&byte,1,&result)==FGOAC_LIFT001_VALUE);
    CHECK(result==UINT32_C(0xFFFEFFF0));
    puts("PASS: modeled fault, result preservation, invalid output, null reset, single-byte high half");
    return 0;
}
