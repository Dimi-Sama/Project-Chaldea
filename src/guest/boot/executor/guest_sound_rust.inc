/* The sound engine's output device in Rust (guest_sound.h). Included by whole_boot.cpp instead of guest_sound.inc. */
static fgo_guest_sound *portable_audio;
template<unsigned Call> static void sound_call(GT *t,cpu_t *s){
    if(portable_audio)fgo_guest_sound_call(Call,s,portable_audio,rva_or(t->cur_ret));else R64(RAX)=0x80004001u;
}
static bool portable_audio_create(const char *mode,bool play){
    fgo_guest_sound_setup d={};d.mode=mode;d.pair=getenv("FGO_AUDIO_PAIR");d.volume=getenv("FGO_AUDIO_VOLUME");d.capture=getenv("FGO_AUDIO_CAPTURE_SECONDS");
    char path[1200];snprintf(path,sizeof path,"%s/audio-capture.wav",work_dir);d.capture_path=path;d.play=play;
    d.log=[](const char *text,uint32_t pass){if(pass)blogf("portable.audio %s; pass=%u",text,hits[0x279f50]);else blogf("portable.audio %s",text);};
    d.signal=[](uint64_t event){guest_event_set(event);};
    static const struct{const char *name;adapter fn;} calls[]={{"unsupported",sound_call<0>},{"IUnknown::QueryInterface",sound_call<1>},{"IUnknown::AddRef",sound_call<2>},{"IUnknown::Release",sound_call<3>},
        {"IMMDeviceEnumerator::GetDefaultAudioEndpoint",sound_call<4>},{"IMMDevice::Activate",sound_call<5>},{"IAudioClient::Initialize",sound_call<6>},{"IAudioClient::GetBufferSize",sound_call<7>},
        {"IAudioClient::GetCurrentPadding",sound_call<8>},{"IAudioClient::IsFormatSupported",sound_call<9>},{"IAudioClient::GetMixFormat",sound_call<10>},{"IAudioClient::GetDevicePeriod",sound_call<11>},
        {"IAudioClient::Start",sound_call<12>},{"IAudioClient::Stop",sound_call<13>},{"IAudioClient::SetEventHandle",sound_call<14>},{"IAudioClient::GetService",sound_call<15>},
        {"IAudioRenderClient::GetBuffer",sound_call<16>},{"IAudioRenderClient::ReleaseBuffer",sound_call<17>}};
    static_assert(sizeof calls/sizeof *calls==FGO_GUEST_SOUND_CALLS,"a name for each call");
    for(unsigned i=0;i<FGO_GUEST_SOUND_CALLS;++i)d.address[i]=portable_host_function(calls[i].name,calls[i].fn);
    portable_audio=fgo_guest_sound_create(&d);return portable_audio!=nullptr;
}
static u64 portable_audio_enumerator(){return fgo_guest_sound_enumerator(portable_audio);}
static u32 portable_audio_backend(){return fgo_guest_sound_backend(portable_audio);}
static fgo_status portable_audio_volume(u32 percent){return portable_audio?fgo_guest_sound_set_volume(portable_audio,percent):FGO_UNAVAILABLE;}
static bool portable_audio_end(const char *path,fgo_guest_sound_summary &sum){return fgo_guest_sound_end(portable_audio,path,&sum)!=0;}
