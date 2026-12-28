/* A path of the image, and bytes for it (whole_boot.cpp, tests/guest_files_compare.cpp). */
static bool portable_file_string(cpu_t *s,u64 address,char *out,size_t capacity) {
    if(!address){errno=EINVAL;return false;}
    for(size_t i=0;i<capacity;++i){out[i]=(char)fgo_lift_memory_read(s,address+i,1);if(!out[i])return true;}
    errno=ENAMETOOLONG;return false;
}
static void portable_file_copy_out(cpu_t *s,u64 address,const unsigned char *data,uint64_t bytes) {
    for(uint64_t n=0;n<bytes;){uint64_t remaining=bytes-n;unsigned width=remaining>=8?8:remaining>=4?4:remaining>=2?2:1;u64 value=0;memcpy(&value,data+n,width);fgo_lift_memory_write(s,address+n,width,value);n+=width;}
}
