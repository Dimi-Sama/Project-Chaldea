#ifndef FGO_SESSION_TEXT_H
#define FGO_SESSION_TEXT_H
#include <stdio.h>
static void json_escape(char *out,size_t capacity,const char *text) {
    size_t n=0;for(const unsigned char *p=(const unsigned char*)text;*p&&n+7<capacity;++p){
        if(*p=='"'||*p=='\\'){out[n++]='\\';out[n++]=(char)*p;}
        else if(*p<32)n+=(size_t)snprintf(out+n,capacity-n,"\\u%04x",*p);
        else out[n++]=(char)*p;
    }out[n]=0;
}
#endif
