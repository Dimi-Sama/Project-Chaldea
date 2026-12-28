/* The sound engine's output device (see whole_boot.cpp, which includes this without the Rust library; tests/sound_compare.cpp
   compares it with src/runtime-rs/src/guest/sound.rs). */
struct PortableAudio {
    u64 vt_enumerator[8],vt_device[8],vt_client[16],vt_render[6];     /* slots hold guest-callable host function addresses */
    u64 enumerator[2],device[2],client[2],render[2];                  /* guest-visible objects: word 0 = vtable */
    u8 mix_format[0x28];                                              /* WAVEFORMATEXTENSIBLE of the device */
    fgo_audio_output *out=nullptr;HANDLE guest_event=nullptr;u32 buffer_frames=0;int16_t *period=nullptr;
    u32 backend=FGO_AUDIO_BACKEND_NULL,pair=FGO_AUDIO_PAIR_FRONT,volume=100,capture_seconds=0;
    bool initialized=false,started=false,fell_back=false;
    std::atomic<u64> buffers{0},releases{0},silent{0},unsupported{0},submit_refused{0};
};
static PortableAudio *portable_audio;
enum : u32 { PA_OK=0,PA_E_NOTIMPL=0x80004001u,PA_E_NOINTERFACE=0x80004002u,PA_E_POINTER=0x80004003u,PA_E_FAIL=0x80004005u,PA_E_INVALIDARG=0x80070057u,
             PA_E_NOT_INITIALIZED=0x88890001u,PA_E_ALREADY_INITIALIZED=0x88890002u,PA_E_BUFFER_TOO_LARGE=0x88890006u,PA_E_UNSUPPORTED_FORMAT=0x88890008u };
static const u8 PA_IID_CLIENT[16]={0x4c,0xad,0xb9,0x1c,0xfa,0xdb,0x32,0x4c,0xb1,0x78,0xc2,0xf5,0x68,0xa7,0x03,0xb2};
static const u8 PA_IID_RENDER[16]={0xfc,0xac,0x94,0xf2,0x46,0x31,0x83,0x44,0xa7,0xbf,0xad,0xdc,0xa7,0xc2,0x60,0xe2};
static void pa_result(cpu_t *s,u32 hr){R64(RAX)=hr;}
static void pa_unsupported(GT *t,cpu_t *s){auto a=portable_audio;
    if(a&&a->unsupported++<16)blogf("portable.audio unsupported interface call (object %llx, from %llx): answered E_NOTIMPL",(unsigned long long)R64(RCX),rva_or(t->cur_ret));
    pa_result(s,PA_E_NOTIMPL);}
static void pa_add_ref(GT *,cpu_t *s){pa_result(s,2);}
static void pa_release(GT *,cpu_t *s){auto a=portable_audio;
    /* The engine releases each interface once, at its own shut-down. Releasing the client ends the stream. */
    if(a&&R64(RCX)==(u64)a->client&&a->out){fgo_audio_output_stop(a->out);a->started=false;blogf("portable.audio client released by the engine: stream stopped; pass=%u",hits[0x279f50]);}
    pa_result(s,0);}
static void pa_query_interface(GT *,cpu_t *s){if(R64(R8_))M64(R64(R8_))=0;pa_result(s,PA_E_NOINTERFACE);}
static void pa_default_endpoint(GT *,cpu_t *s){auto a=portable_audio;
    if(!R64(R9_)){pa_result(s,PA_E_POINTER);return;}
    if(R32(RDX)!=0){M64(R64(R9_))=0;pa_result(s,PA_E_INVALIDARG);return;}      /* only the render endpoint exists */
    M64(R64(R9_))=(u64)a->device;pa_result(s,PA_OK);}
static void pa_activate(GT *,cpu_t *s){auto a=portable_audio;const u64 iid=R64(RDX),out=M64(R64(RSP)+0x20);
    if(!iid||!out){pa_result(s,PA_E_POINTER);return;}
    if(memcmp((const void*)iid,PA_IID_CLIENT,16)){M64(out)=0;pa_result(s,PA_E_NOINTERFACE);return;}
    M64(out)=(u64)a->client;pa_result(s,PA_OK);}
/* The one format the device has: what the image mixes (WAVEFORMATEXTENSIBLE, PCM sub-format). */
static bool pa_format_ok(u64 f){
    return f&&M16(f)==0xfffe&&M16(f+2)==4&&M32(f+4)==44100&&M16(f+0xe)==16&&M16(f+0xc)==8&&M16(f+0x10)>=0x16&&M32(f+0x18)==1&&M32(f+0x1c)==0x00100000;}
static void pa_is_format_supported(GT *,cpu_t *s){pa_result(s,pa_format_ok(R64(R8_))?PA_OK:PA_E_UNSUPPORTED_FORMAT);}
static void pa_get_mix_format(GT *,cpu_t *s){auto a=portable_audio;if(!R64(RDX)){pa_result(s,PA_E_POINTER);return;}M64(R64(RDX))=(u64)a->mix_format;pa_result(s,PA_OK);}
static void pa_get_device_period(GT *,cpu_t *s){
    if(R64(RDX))M64(R64(RDX))=100000;                                            /* default period: 10 ms, in 100 ns units */
    if(R64(R8_))M64(R64(R8_))=100000;                                            /* minimum period: the same */
    pa_result(s,PA_OK);}
static void pa_period_ready(void *user){auto a=(PortableAudio*)user;if(a->guest_event)guest_event_set((u64)a->guest_event);}
static void pa_initialize(GT *,cpu_t *s){auto a=portable_audio;
    const u32 flags=R32(R8_);const long long duration=(long long)R64(R9_);const u64 format=M64(R64(RSP)+0x28);
    if(a->initialized){pa_result(s,PA_E_ALREADY_INITIALIZED);return;}
    if(!pa_format_ok(format)){pa_result(s,PA_E_UNSUPPORTED_FORMAT);return;}
    if(!(flags&0x40000)||duration<10000||duration>2000000){pa_result(s,PA_E_INVALIDARG);return;}   /* event driven, 1 ms .. 200 ms */
    const u32 frames=(u32)((double)duration*44100.0/10000000.0+0.5);
    fgo_audio_output_desc d={};d.version=FGO_AUDIO_OUTPUT_VERSION;d.backend=a->backend;d.source={4,44100,16};d.period_frames=frames;
    d.stereo_pair=a->pair;d.volume_percent=a->volume;d.period_ready=pa_period_ready;d.user=a;
    char path[1200];snprintf(path,sizeof path,"%s/audio-capture.wav",work_dir);
    if(a->capture_seconds){d.capture_path_utf8=path;d.capture_seconds=a->capture_seconds;}
    fgo_status st=fgo_audio_output_open(&d,&a->out);
    if(st==FGO_UNAVAILABLE&&a->backend==FGO_AUDIO_BACKEND_DEVICE){
        blogf("portable.audio no output device could be opened: continuing without one (the engine runs, nothing is heard)");
        a->backend=FGO_AUDIO_BACKEND_NULL;a->fell_back=true;d.backend=FGO_AUDIO_BACKEND_NULL;st=fgo_audio_output_open(&d,&a->out);}
    if(st!=FGO_OK){blogf("portable.audio output unavailable (status %u): Initialize fails",(u32)st);pa_result(s,PA_E_FAIL);return;}
    a->buffer_frames=frames;a->period=(int16_t*)calloc((size_t)frames*4,sizeof(int16_t));a->initialized=true;
    fgo_audio_output_stats os={};fgo_audio_output_stats_get(a->out,&os);
    blogf("portable.audio device initialised by the engine: 4 ch 44100 Hz 16 bit, period %u frames (%.1f ms), share mode %u, backend %s%s, device mix %u ch %u Hz, pair %s, volume %u%%; pass=%u",
          frames,(double)frames*1000.0/44100.0,(u32)R32(RDX),a->backend==FGO_AUDIO_BACKEND_DEVICE?"system default output":"none",a->fell_back?" (fallback)":"",
          os.device_channels,os.device_sample_rate,a->pair==FGO_AUDIO_PAIR_REAR?"rear (channels 2,3)":"front (channels 0,1)",a->volume,hits[0x279f50]);
    pa_result(s,PA_OK);}
static void pa_get_buffer_size(GT *,cpu_t *s){auto a=portable_audio;if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}if(!R64(RDX)){pa_result(s,PA_E_POINTER);return;}M32(R64(RDX))=a->buffer_frames;pa_result(s,PA_OK);}
static void pa_get_padding(GT *,cpu_t *s){auto a=portable_audio;if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}if(R64(RDX))M32(R64(RDX))=0;pa_result(s,PA_OK);}
static void pa_set_event(GT *,cpu_t *s){auto a=portable_audio;if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}if(!R64(RDX)){pa_result(s,PA_E_INVALIDARG);return;}a->guest_event=(HANDLE)R64(RDX);pa_result(s,PA_OK);}
static void pa_get_service(GT *,cpu_t *s){auto a=portable_audio;const u64 iid=R64(RDX),out=R64(R8_);
    if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}
    if(!iid||!out){pa_result(s,PA_E_POINTER);return;}
    if(memcmp((const void*)iid,PA_IID_RENDER,16)){M64(out)=0;pa_result(s,PA_E_NOINTERFACE);return;}
    M64(out)=(u64)a->render;pa_result(s,PA_OK);}
static void pa_start(GT *,cpu_t *s){auto a=portable_audio;
    if(!a->initialized||!a->guest_event){pa_result(s,PA_E_NOT_INITIALIZED);return;}
    a->started=true;fgo_audio_output_start(a->out);
    blogf("portable.audio stream started by the engine; pass=%u",hits[0x279f50]);pa_result(s,PA_OK);}
static void pa_stop(GT *,cpu_t *s){auto a=portable_audio;if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}
    a->started=false;fgo_audio_output_stop(a->out);blogf("portable.audio stream stopped by the engine; pass=%u",hits[0x279f50]);pa_result(s,PA_OK);}
static void pa_get_buffer(GT *,cpu_t *s){auto a=portable_audio;
    if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}
    if(!R64(R8_)){pa_result(s,PA_E_POINTER);return;}
    if(R32(RDX)!=a->buffer_frames){M64(R64(R8_))=0;pa_result(s,PA_E_BUFFER_TOO_LARGE);return;}     /* the engine always asks for the whole buffer */
    ++a->buffers;M64(R64(R8_))=(u64)a->period;pa_result(s,PA_OK);}
static void pa_release_buffer(GT *,cpu_t *s){auto a=portable_audio;
    if(!a->initialized){pa_result(s,PA_E_NOT_INITIALIZED);return;}
    const u32 frames=R32(RDX),silent=R32(R8_)&2;
    if(!frames){pa_result(s,PA_OK);return;}
    if(frames!=a->buffer_frames){pa_result(s,PA_E_INVALIDARG);return;}
    ++a->releases;if(silent)++a->silent;
    /* A period the queue cannot take (it was not asked for) is dropped and counted; the engine's loop goes on. */
    if(fgo_audio_output_submit(a->out,a->period,frames,silent)!=FGO_OK)++a->submit_refused;
    pa_result(s,PA_OK);}
static bool portable_audio_create(const char *mode,bool play){
        auto a=new PortableAudio;
        a->backend=mode?(!strcmp(mode,"device")?FGO_AUDIO_BACKEND_DEVICE:FGO_AUDIO_BACKEND_NULL):play?FGO_AUDIO_BACKEND_DEVICE:FGO_AUDIO_BACKEND_NULL;
        const char *pair=getenv("FGO_AUDIO_PAIR"),*volume=getenv("FGO_AUDIO_VOLUME"),*capture=getenv("FGO_AUDIO_CAPTURE_SECONDS");
        a->pair=pair&&!strcmp(pair,"rear")?FGO_AUDIO_PAIR_REAR:FGO_AUDIO_PAIR_FRONT;
        if(volume){const long v=strtol(volume,nullptr,10);a->volume=v<0?0u:v>100?100u:(u32)v;}
        if(capture){const long v=strtol(capture,nullptr,10);a->capture_seconds=v<0?0u:v>3600?3600u:(u32)v;}
        const u64 unsupported=portable_host_function("unsupported",pa_unsupported),query=portable_host_function("IUnknown::QueryInterface",pa_query_interface),
                  add=portable_host_function("IUnknown::AddRef",pa_add_ref),release=portable_host_function("IUnknown::Release",pa_release);
        auto fill=[&](u64 *table,unsigned n){for(unsigned i=0;i<n;++i)table[i]=unsupported;table[0]=query;table[1]=add;table[2]=release;};
        fill(a->vt_enumerator,8);fill(a->vt_device,8);fill(a->vt_client,16);fill(a->vt_render,6);
        a->vt_enumerator[4]=portable_host_function("IMMDeviceEnumerator::GetDefaultAudioEndpoint",pa_default_endpoint);
        a->vt_device[3]=portable_host_function("IMMDevice::Activate",pa_activate);
        a->vt_client[3]=portable_host_function("IAudioClient::Initialize",pa_initialize);
        a->vt_client[4]=portable_host_function("IAudioClient::GetBufferSize",pa_get_buffer_size);
        a->vt_client[6]=portable_host_function("IAudioClient::GetCurrentPadding",pa_get_padding);
        a->vt_client[7]=portable_host_function("IAudioClient::IsFormatSupported",pa_is_format_supported);
        a->vt_client[8]=portable_host_function("IAudioClient::GetMixFormat",pa_get_mix_format);
        a->vt_client[9]=portable_host_function("IAudioClient::GetDevicePeriod",pa_get_device_period);
        a->vt_client[10]=portable_host_function("IAudioClient::Start",pa_start);
        a->vt_client[11]=portable_host_function("IAudioClient::Stop",pa_stop);
        a->vt_client[13]=portable_host_function("IAudioClient::SetEventHandle",pa_set_event);
        a->vt_client[14]=portable_host_function("IAudioClient::GetService",pa_get_service);
        a->vt_render[3]=portable_host_function("IAudioRenderClient::GetBuffer",pa_get_buffer);
        a->vt_render[4]=portable_host_function("IAudioRenderClient::ReleaseBuffer",pa_release_buffer);
        a->enumerator[0]=(u64)a->vt_enumerator;a->device[0]=(u64)a->vt_device;a->client[0]=(u64)a->vt_client;a->render[0]=(u64)a->vt_render;
        u8 *f=a->mix_format;memset(f,0,sizeof a->mix_format);
        const u16 tag=0xfffe,channels=4,align=8,bits=16,extra=0x16;const u32 rate=44100,bytes=rate*align,mask=0x33;
        memcpy(f,&tag,2);memcpy(f+2,&channels,2);memcpy(f+4,&rate,4);memcpy(f+8,&bytes,4);memcpy(f+0xc,&align,2);memcpy(f+0xe,&bits,2);memcpy(f+0x10,&extra,2);
        memcpy(f+0x12,&bits,2);memcpy(f+0x14,&mask,4);
        static const u8 pcm[16]={0x01,0x00,0x00,0x00,0x00,0x00,0x10,0x00,0x80,0x00,0x00,0xaa,0x00,0x38,0x9b,0x71};memcpy(f+0x18,pcm,16);
        portable_audio=a;
        return true;
}
static u64 portable_audio_enumerator(){return (u64)portable_audio->enumerator;}
static u32 portable_audio_backend(){return portable_audio->backend;}
static fgo_status portable_audio_volume(u32 percent){fgo_status st=FGO_UNAVAILABLE;if(portable_audio){portable_audio->volume=percent;if(portable_audio->out)st=fgo_audio_output_set_volume(portable_audio->out,percent);}return st;}
static bool portable_audio_end(const char *path,fgo_guest_sound_summary &sum){
    auto a=portable_audio;fgo_audio_output_stats os={};if(a->out)fgo_audio_output_stats_get(a->out,&os);
    sum.initialized=a->initialized;sum.backend=a->backend;sum.period_frames=a->buffer_frames;sum.unsupported=(u32)a->unsupported.load();sum.refused=a->submit_refused.load();sum.output=os;
    FILE *f=fopen(path,"w");bool written=f!=nullptr;
    if(f){
    fprintf(f,"{\"device\":\"OWNED_PERIOD_DEVICE\",\"engineSetupRva\":\"d399e0\",\"renderThreadRva\":\"d3ad90\",\"initialized\":%s,\"started\":%s,\"backend\":\"%s\",\"fellBackToNone\":%s,"
              "\"sourceChannels\":4,\"sourceRate\":44100,\"sourceBits\":16,\"periodFrames\":%u,\"pair\":\"%s\",\"volumePercent\":%u,\"deviceMixChannels\":%u,\"deviceMixRate\":%u,\"deviceBufferFrames\":%u,"
              "\"buffersTaken\":%llu,\"buffersReleased\":%llu,\"periodsSubmitted\":%llu,\"periodsRefused\":%llu,\"silentPeriods\":%llu,\"audiblePeriods\":%llu,\"framesSubmitted\":%llu,\"framesPlayed\":%llu,"
              "\"underrunFrames\":%llu,\"periodRequests\":%llu,\"deviceErrors\":%llu,\"peak\":%u,\"captureFrames\":%llu,\"unsupportedCalls\":%llu,\"samplesGeneratedByHost\":0}\n",
            a->initialized?"true":"false",os.started?"true":"false",a->backend==FGO_AUDIO_BACKEND_DEVICE?"system-default-output":"none",a->fell_back?"true":"false",
            a->buffer_frames,a->pair==FGO_AUDIO_PAIR_REAR?"rear":"front",a->volume,os.device_channels,os.device_sample_rate,os.device_buffer_frames,
            (unsigned long long)a->buffers.load(),(unsigned long long)a->releases.load(),(unsigned long long)os.periods_submitted,(unsigned long long)a->submit_refused.load(),
            (unsigned long long)os.silent_periods,(unsigned long long)os.audible_periods,(unsigned long long)os.frames_submitted,(unsigned long long)os.frames_played,
            (unsigned long long)os.underrun_frames,(unsigned long long)os.requests,(unsigned long long)os.device_errors,os.peak,(unsigned long long)os.capture_frames,(unsigned long long)a->unsupported.load());
    if(fclose(f))written=false;}
    blogf("portable.audio summary: %llu periods (%llu audible, %llu silent), %llu frames played, %llu underrun frames, peak %u, %llu device errors",(unsigned long long)os.periods_submitted,
          (unsigned long long)os.audible_periods,(unsigned long long)os.silent_periods,(unsigned long long)os.frames_played,(unsigned long long)os.underrun_frames,os.peak,(unsigned long long)os.device_errors);
    /* The stream is closed here, after the guest's threads have stopped: the engine's own Release may not have run. */
    if(a->out){fgo_audio_output_close(a->out);a->out=nullptr;}
    return written;
}
