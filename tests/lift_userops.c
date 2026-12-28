/* The opaque SSE operations of the translated image (lift_userops.h) after the dispatch change: every
   operation gives bit-identical results to the former name-comparison implementation (tests/reference, the header as
   it was before the change), on deterministic random operands with special values mixed in, for every operand size the
   lifter emits; a reused name buffer is classified by its contents; unknown names are refused. */
#include "../src/guest/boot/executor/lift_userops.h"
#include "reference/lift_userops_strcmp.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(test) do { checks++;if(!(test)){fprintf(stderr,"lift userops contract line %d: %s\n",__LINE__,#test);return 1;} } while(0)

static uint64_t seed=0x9e3779b97f4a7c15ull;
static uint32_t next32(void){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;return (uint32_t)(seed>>16);}
static void operand(unsigned char *v){
    for(int i=0;i<16;i+=4){
        uint32_t x=next32();
        switch(next32()%8){                                       /* special values, then ordinary floats and raw bits */
        case 0:x=0;break;case 1:x=0x80000000u;break;case 2:x=0x7fc00001u;break;case 3:x=0x7f800000u;break;
        case 4:x=0x00000005u;break;case 5:{float f=(float)((int)(next32()%2001)-1000)/7.0f;memcpy(&x,&f,4);}break;default:break;}
        memcpy(v+i,&x,4);
    }
}
int main(void){
    for(int op=1;op<LU_COUNT;++op){
        const char *name=lu_names[op];
        static const unsigned char shapes[][3]={{16,16,1},{16,4,1},{16,8,1},{4,4,1},{8,8,1}};
        for(unsigned shape=0;shape<sizeof shapes/sizeof *shapes;++shape)
            for(int round=0;round<400;++round){
                unsigned char a[16],b[16],imm[4]={0};operand(a);operand(b);imm[0]=(unsigned char)next32();
                const unsigned char sizes[3]={shapes[shape][0],shapes[shape][1],shapes[shape][2]};
                const void *args[4]={a,b,imm,sizes};
                const int nargs=(round&1)?3:2;
                const void *args2[3]={a,b,sizes};
                const void **use=nargs==3?args:args2;
                unsigned char got[16],want[16];memset(got,0xcd,16);memset(want,0xcd,16);
                const int g=lift_userop(name,got,16,nargs,use),w=reference_lift_userop(name,want,16,nargs,use);
                CHECK(g==w&&g==1);
                if(memcmp(got,want,16)){fprintf(stderr,"%s differs (shape %u, round %d)\n",name,shape,round);CHECK(0);}
            }
    }
    /* A buffer that names different operations over time is classified by what it holds. */
    {
        char buffer[32];unsigned char a[16],b[16],got[16],want[16];const unsigned char sizes[2]={16,16};const void *args[3]={a,b,sizes};
        for(int round=0;round<200;++round){
            const char *name=lu_names[1+next32()%(LU_COUNT-1)];snprintf(buffer,sizeof buffer,"%s",name);operand(a);operand(b);
            CHECK(lift_userop(buffer,got,16,2,args)==1&&reference_lift_userop(name,want,16,2,args)==1&&!memcmp(got,want,16));
        }
        snprintf(buffer,sizeof buffer,"cpuid");CHECK(lift_userop(buffer,got,16,2,args)==0);
        CHECK(lift_userop("LOCK",got,16,2,args)==0&&lift_userop("vfmadd231ps",got,16,2,args)==0);
        CHECK(lift_userop("dpps",NULL,16,2,args)==0&&lift_userop("dpps",got,16,1,args)==0);
    }
    printf("PASS lift userops: %u checks; %d operations bit-identical to the name-comparison implementation\n",checks,LU_COUNT-1);
    return 0;
}
