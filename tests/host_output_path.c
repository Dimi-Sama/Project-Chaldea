/* Windows package relocation contract. Uses only disposable owned directories,
 * no image, guest execution, personal profiles or external filesystem writes. */
#define _CRT_SECURE_NO_WARNINGS
#include "host_image.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { ++checks; if (!(x)) { fprintf(stderr,"output path line %d: %s\n",__LINE__,#x); return 1; } } while (0)
int main(int argc,char **argv) {
    unsigned checks=0;
    char root[4096],session[4096],path[4096]; wchar_t wide[4096];
    if(argc!=2)return 2;
    CHECK(fgo_host_root(argv[1],root)==FGO_OK);
    snprintf(session,sizeof session,"%s/build/boot-p2/session",root);
    CHECK(fgo_host_directory(session,1)==FGO_OK);
    CHECK(_putenv_s("FGO_OUTPUT_ROOT",root)==0);
    CHECK(fgo_guest_host_output_path(session,wide,"boot-p2",1)==FGO_OK);
    snprintf(path,sizeof path,"%s/report.json",session);
    CHECK(fgo_guest_host_output_path(path,wide,"boot-p2",0)==FGO_OK);
    CHECK(fgo_guest_host_output_path(path,wide,"boot-p2",1)!=FGO_OK);
    snprintf(path,sizeof path,"%s/build/boot-p2-sibling",root);
    CHECK(fgo_host_directory(path,1)==FGO_OK);
    CHECK(fgo_guest_host_output_path(path,wide,"boot-p2",1)==FGO_INVALID);
    snprintf(path,sizeof path,"%s/../..",session);
    CHECK(fgo_guest_host_output_path(path,wide,"boot-p2",1)==FGO_INVALID);
    snprintf(path,sizeof path,"%s/report:stream",session);
    CHECK(fgo_guest_host_output_path(path,wide,"boot-p2",0)==FGO_INVALID);
    CHECK(fgo_guest_host_output_path(session,wide,"p3",1)==FGO_INVALID);
    CHECK(fgo_guest_host_output_path(session,wide,"unknown",1)==FGO_INVALID);
    CHECK(_putenv_s("FGO_OUTPUT_ROOT","relative-root")==0);
    CHECK(fgo_guest_host_output_path(session,wide,"boot-p2",1)==FGO_INVALID);
    CHECK(_putenv_s("FGO_OUTPUT_ROOT","")==0);
    CHECK(fgo_guest_host_output_path(session,wide,"boot-p2",1)==FGO_INVALID);
    printf("PASS: relocated Windows output path (%u checks), containment, phase, traversal, streams, missing directories and explicit root\n",checks);
    return 0;
}
