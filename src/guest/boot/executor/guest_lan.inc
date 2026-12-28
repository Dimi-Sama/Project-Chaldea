/* The image's socket calls on the virtual LAN (see whole_boot.cpp, which includes this without the Rust library;
   tests/network_compare.cpp compares it with src/runtime-rs/src/guest/network.rs). */
/* error by reference: the call that fills it is the argument before it, and Windows' compilers evaluate the last argument first */
static void lan_int(cpu_t *s,int32_t result,const int32_t &error){if(result<0)portable_offline_wsa_error=error;R64(RAX)=(u64)(u32)result;}
static bool lan_address_in(u64 address,int32_t length,fgo_vlan_endpoint *out){
    if(!address||length<16)return false;
    const u8 *b=(const u8*)address;if(b[0]!=2||b[1]!=0)return false;
    out->port=(u16)(b[2]<<8|b[3]);memcpy(out->address,b+4,4);return true;
}
static void lan_address_out(u64 address,const fgo_vlan_endpoint &e){
    u8 *b=(u8*)address;memset(b,0,16);b[0]=2;b[2]=(u8)(e.port>>8);b[3]=(u8)e.port;memcpy(b+4,e.address,4);
}
static void portable_lan_bind(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;
    if(!lan_address_in(R64(RDX),(int32_t)R32(R8_),&e)){lan_refuse(t,s,"bind",10014);return;}
    lan_int(s,fgo_vlan_bind(lan,R64(RCX),&e,&error),error);
}
static void portable_lan_listen(GT *t,cpu_t *s){auto lan=lan_or_stop(t,s);int32_t error=0;lan_int(s,fgo_vlan_listen(lan,R64(RCX),(int32_t)R32(RDX),&error),error);}
static void portable_lan_accept(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;u64 address=R64(RDX),length=R64(R8_);
    if(address&&(!length||(int32_t)(u32)M32(length)<16)){lan_refuse(t,s,"accept",10014,true);return;}
    u64 value=fgo_vlan_accept(lan,R64(RCX),&e,&error);
    if(value==FGO_VLAN_INVALID_SOCKET)portable_offline_wsa_error=error;
    else if(address){lan_address_out(address,e);M32(length)=16;}
    R64(RAX)=value;
}
static void portable_lan_connect(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;
    if(!lan_address_in(R64(RDX),(int32_t)R32(R8_),&e)){lan_refuse(t,s,"connect",10014);return;}
    lan_int(s,fgo_vlan_connect(lan,R64(RCX),&e,&error),error);
}
static void portable_lan_send(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);int32_t error=0;if(R32(R9_))portable_unavailable(t,s); /* no flag was ever passed */
    lan_int(s,fgo_vlan_send(lan,R64(RCX),(const void*)R64(RDX),(int32_t)R32(R8_),&error),error);
}
static void portable_lan_receive(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);int32_t error=0;if(R32(R9_))portable_unavailable(t,s);
    lan_int(s,fgo_vlan_receive(lan,R64(RCX),(void*)R64(RDX),(int32_t)R32(R8_),&error),error);
}
static void portable_lan_send_to(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;if(R32(R9_))portable_unavailable(t,s);
    u64 to=M64(R64(RSP)+0x20);int32_t length=(int32_t)(u32)M32(R64(RSP)+0x28);
    if(!lan_address_in(to,length,&e)){lan_refuse(t,s,"sendto",10014);return;}
    lan_int(s,fgo_vlan_send_to(lan,R64(RCX),(const void*)R64(RDX),(int32_t)R32(R8_),&e,&error),error);
}
static void portable_lan_receive_from(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;if(R32(R9_))portable_unavailable(t,s);
    u64 from=M64(R64(RSP)+0x20),length=M64(R64(RSP)+0x28);
    if(from&&(!length||(int32_t)(u32)M32(length)<16)){lan_refuse(t,s,"recvfrom",10014);return;}
    int32_t result=fgo_vlan_receive_from(lan,R64(RCX),(void*)R64(RDX),(int32_t)R32(R8_),&e,&error);
    if(result>=0&&from){lan_address_out(from,e);M32(length)=16;}
    lan_int(s,result,error);
}
static void portable_lan_select(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);u64 sets[3]={R64(RDX),R64(R8_),R64(R9_)},timeout=M64(R64(RSP)+0x20);
    uint64_t handles[2][64];uint32_t count[2]={0,0};int32_t error=0;
    for(int k=0;k<2;++k)if(sets[k]){
        u32 n=M32(sets[k]);if(n>64){lan_refuse(t,s,"select",10022);return;}
        count[k]=n;for(u32 i=0;i<n;++i)handles[k][i]=M64(sets[k]+8+8ull*i);
    }
    uint64_t wait=FGO_VLAN_WAIT_FOREVER;
    if(timeout){
        int32_t seconds=(int32_t)(u32)M32(timeout),micro=(int32_t)(u32)M32(timeout+4);
        if(seconds<0||micro<0){lan_refuse(t,s,"select",10022);return;}
        wait=(uint64_t)seconds*1000000000ull+(uint64_t)micro*1000ull;
    }
    int32_t result=fgo_vlan_select(lan,handles[0],&count[0],handles[1],&count[1],wait,&error);
    if(result>=0){
        for(int k=0;k<2;++k)if(sets[k]){M32(sets[k])=count[k];for(u32 i=0;i<count[k];++i)M64(sets[k]+8+8ull*i)=handles[k][i];}
        if(sets[2])M32(sets[2])=0; /* no exceptional condition exists on this segment */
    }
    lan_int(s,result,error);
}
static void portable_lan_option_set(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);int32_t error=0;u64 value=R64(R9_);int32_t length=(int32_t)(u32)M32(R64(RSP)+0x20);
    if(!value||length<4){lan_refuse(t,s,"setsockopt",10014);return;}
    lan_int(s,fgo_vlan_option_set(lan,R64(RCX),(int32_t)R32(RDX),(int32_t)R32(R8_),(u32)M32(value),&error),error);
}
static void portable_lan_option_get(GT *t,cpu_t *s){
    auto lan=lan_or_stop(t,s);int32_t error=0;u64 value=R64(R9_),length=M64(R64(RSP)+0x20);uint32_t got=0;
    if(!value||!length||(int32_t)(u32)M32(length)<4){lan_refuse(t,s,"getsockopt",10014);return;}
    int32_t result=fgo_vlan_option_get(lan,R64(RCX),(int32_t)R32(RDX),(int32_t)R32(R8_),&got,&error);
    if(!result){M32(value)=got;M32(length)=4;}
    lan_int(s,result,error);
}
static void lan_name(GT *t,cpu_t *s,bool peer){
    auto lan=lan_or_stop(t,s);fgo_vlan_endpoint e={};int32_t error=0;u64 address=R64(RDX),length=R64(R8_);
    if(!address||!length||(int32_t)(u32)M32(length)<16){lan_refuse(t,s,peer?"getpeername":"getsockname",10014);return;}
    int32_t result=peer?fgo_vlan_peer_name(lan,R64(RCX),&e,&error):fgo_vlan_local_name(lan,R64(RCX),&e,&error);
    if(!result){lan_address_out(address,e);M32(length)=16;}
    lan_int(s,result,error);
}
static void portable_lan_local_name(GT *t,cpu_t *s){lan_name(t,s,false);}
static void portable_lan_peer_name(GT *t,cpu_t *s){lan_name(t,s,true);}
static void portable_lan_shutdown(GT *t,cpu_t *s){auto lan=lan_or_stop(t,s);int32_t error=0;lan_int(s,fgo_vlan_shutdown(lan,R64(RCX),(int32_t)R32(RDX),&error),error);}
static void portable_lan_close(GT *t,cpu_t *s){auto lan=lan_or_stop(t,s);int32_t error=0;lan_int(s,fgo_vlan_close(lan,R64(RCX),&error),error);}
static void portable_lan_ioctl(GT *t,cpu_t *s){
    /* Only the keep-alive timing request of 0x821bd0: code 0x98000004, input {u32 on, u32 idle ms,
       u32 interval ms}, no overlapped operation. */
    auto lan=lan_or_stop(t,s);u64 in=R64(R8_),returned=M64(R64(RSP)+0x30),overlapped=M64(R64(RSP)+0x38),completion=M64(R64(RSP)+0x40);
    if(R32(RDX)!=0x98000004u||!in||R32(R9_)<12||overlapped||completion)portable_unavailable(t,s);
    int32_t error=0,result=fgo_vlan_keepalive_set(lan,R64(RCX),(u32)M32(in),(u32)M32(in+4),(u32)M32(in+8),&error);
    if(!result&&returned)M32(returned)=0;
    lan_int(s,result,error);
}
