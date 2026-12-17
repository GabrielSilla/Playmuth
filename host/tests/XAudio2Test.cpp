// XAudio2 voice graph: Azimuth's layout (sources -> 8-channel submix -> master),
// packed XAUDIO2_BUFFER / XAUDIO2_VOICE_STATE, destroying a submix still in use.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %d: %s\n",__LINE__,#x);std::exit(1);}}while(0)
extern "C" {
int32_t win_XAudio2Create(void**,uint32_t,uint32_t);
int32_t xaudio_CreateMasteringVoice(void*,void**,uint32_t,uint32_t,uint32_t,const uint16_t*,const void*,uint32_t);
int32_t xaudio_CreateSubmixVoice(void*,void**,uint32_t,uint32_t,uint32_t,uint32_t,const void*,const void*);
int32_t xaudio_CreateSourceVoice(void*,void**,const void*,uint32_t,float,void*,const void*,const void*);
int32_t xaudio_SetOutputMatrix(void*,void*,uint32_t,uint32_t,const float*,uint32_t);
void xaudio_GetOutputMatrix(void*,void*,uint32_t,uint32_t,float*);
int32_t xaudio_SetOutputVoices(void*,const void*);
int32_t xaudio_SubmitSourceBuffer(void*,const void*,const void*);
int32_t xaudio_Start(void*,uint32_t,uint32_t);
void xaudio_GetState(void*,void*,uint32_t);
void xaudio_DestroyVoice(void*);
}
void xaudioRenderForTest(void*,std::vector<float>&,uint32_t);
bool xaudioMixesForTest(void*);
#include <string>
// The mixer thread needs a guest process; the test mixes by itself.
extern "C" void* __wrap_win_CreateThread(void*,size_t,void*,void*,uint32_t,uint32_t* id){if(id)*id=1;return reinterpret_cast<void*>(1);}
namespace azimuth::win32 {
void log(const std::string& text){std::printf("log: %s\n",text.c_str());}
void stopGuest(const std::string& reason){std::printf("STOP: %s\n",reason.c_str());std::exit(2);}
}

#pragma pack(push,1)
struct Format {uint16_t tag,channels;uint32_t rate,bytesPerSecond;uint16_t align,bits,extra;};
struct SendDescriptor {uint32_t flags;void* voice;};
struct Sends {uint32_t count;SendDescriptor* list;};
struct Buffer {uint32_t flags,bytes;const uint8_t* data;uint32_t playBegin,playLength,loopBegin,loopLength,loopCount;void* context;};
#pragma pack(pop)
static_assert(sizeof(SendDescriptor)==12&&sizeof(Sends)==12&&sizeof(Buffer)==44,"xaudio2.h layouts");

bool near(float a,float b){return std::fabs(a-b)<1e-3f;}
int main() {
    void* e=nullptr;CHECK(win_XAudio2Create(&e,0,0)==0&&e);
    void* master=nullptr;CHECK(xaudio_CreateMasteringVoice(e,&master,2,48000,0,nullptr,nullptr,0)==0);
    // Bink's intro voices: no StartEngine, the engine mixes from its creation.
    CHECK(xaudioMixesForTest(e));
    // Azimuth: an 8-channel submix at 48 kHz sending to the master, with a downmix matrix.
    SendDescriptor toMaster{0,master};Sends masterSends{1,&toMaster};
    void* submix=nullptr;CHECK(xaudio_CreateSubmixVoice(e,&submix,8,48000,0,0,&masterSends,nullptr)==0&&submix);
    float downmix[16]={};downmix[0]=0.5f;downmix[8+1]=0.25f;   // [destination*8+source]
    CHECK(xaudio_SetOutputMatrix(submix,master,8,2,downmix,0)==0);
    CHECK(xaudio_SetOutputMatrix(submix,master,2,2,downmix,0)!=0);
    float back[16];xaudio_GetOutputMatrix(submix,master,8,2,back);CHECK(!std::memcmp(back,downmix,sizeof back));
    // Each source sends to the submix.
    Format pcm{1,2,48000,48000*4,4,16,0};
    SendDescriptor toSubmix{0,submix};Sends submixSends{1,&toSubmix};
    void* src=nullptr;CHECK(xaudio_CreateSourceVoice(e,&src,&pcm,0,2.0f,nullptr,&submixSends,nullptr)==0&&src);
    std::vector<int16_t> samples(48000*2);
    for(size_t i=0;i<samples.size();i+=2){samples[i]=16384;samples[i+1]=-16384;}
    int context=7;
    Buffer b{0,uint32_t(samples.size()*2),reinterpret_cast<const uint8_t*>(samples.data()),0,0,0,0,0,&context};
    CHECK(xaudio_SubmitSourceBuffer(src,&b,nullptr)==0);
    CHECK(xaudio_Start(src,0,0)==0);
    std::vector<float> out;xaudioRenderForTest(e,out,480);
    CHECK(out.size()==960);
    CHECK(near(out[200],0.5f*0.5f)&&near(out[201],-0.5f*0.25f));
    // XAUDIO2_VOICE_STATE: 20 bytes, SamplesPlayed at 12; the caller's next bytes untouched.
    uint8_t state[24];std::memset(state,0xcd,sizeof state);xaudio_GetState(src,state,0);
    void* ctx;uint32_t queued;uint64_t played;
    std::memcpy(&ctx,state,8);std::memcpy(&queued,state+8,4);std::memcpy(&played,state+12,8);
    CHECK(ctx==&context&&queued==1&&played>=479&&played<=481);
    CHECK(state[20]==0xcd&&state[23]==0xcd);
    // A source with no sends plays on the master, through the default matrix.
    void* direct=nullptr;CHECK(xaudio_CreateSourceVoice(e,&direct,&pcm,0,2.0f,nullptr,nullptr,nullptr)==0);
    std::vector<int16_t> quiet(4800*2,8192);
    Buffer d{0,uint32_t(quiet.size()*2),reinterpret_cast<const uint8_t*>(quiet.data()),0,0,0,0,0,nullptr};
    CHECK(xaudio_SubmitSourceBuffer(direct,&d,nullptr)==0&&xaudio_Start(direct,0,0)==0);
    xaudioRenderForTest(e,out,480);
    CHECK(near(out[200],0.25f+0.25f)&&near(out[201],-0.125f+0.25f));
    // Sends to a voice not in the engine are refused; SetOutputVoices reroutes.
    int bogus;SendDescriptor bad{0,&bogus};Sends badSends{1,&bad};
    void* refused=&bogus;CHECK(xaudio_CreateSourceVoice(e,&refused,&pcm,0,2.0f,nullptr,&badSends,nullptr)!=0&&!refused);
    Sends none{0,nullptr};CHECK(xaudio_SetOutputVoices(direct,&none)==0);
    xaudioRenderForTest(e,out,480);CHECK(near(out[200],0.25f)&&near(out[201],-0.125f));
    CHECK(xaudio_SetOutputVoices(direct,nullptr)==0);
    xaudioRenderForTest(e,out,480);CHECK(near(out[200],0.5f));
    // Without a matrix, 7.1 folds to stereo: centre and surrounds at -3 dB, no LFE.
    void* surround=nullptr;CHECK(xaudio_CreateSubmixVoice(e,&surround,8,48000,0,0,&masterSends,nullptr)==0);
    float fold[16];xaudio_GetOutputMatrix(surround,master,8,2,fold);
    CHECK(fold[0]==1&&fold[1]==0&&near(fold[2],0.7071f)&&fold[3]==0&&near(fold[4],0.7071f)&&fold[5]==0&&near(fold[6],0.7071f));
    CHECK(fold[8]==0&&fold[9]==1&&near(fold[10],0.7071f)&&fold[11]==0&&fold[12]==0&&near(fold[13],0.7071f)&&near(fold[15],0.7071f));
    // Quad (FL FR BL BR) keeps its rear pair at -3 dB.
    float quad[8];xaudio_GetOutputMatrix(surround,master,4,2,quad);
    CHECK(quad[0]==1&&quad[1]==0&&near(quad[2],0.7071f)&&quad[3]==0&&quad[4]==0&&quad[5]==1&&quad[6]==0&&near(quad[7],0.7071f));
    xaudio_DestroyVoice(surround);
    // A submix sends only to a later stage: not to its own, an earlier one or itself.
    void* late=nullptr;CHECK(xaudio_CreateSubmixVoice(e,&late,2,48000,0,1,&masterSends,nullptr)==0&&late);
    SendDescriptor toLate{0,late};Sends lateSends{1,&toLate};
    void* same=&bogus;CHECK(xaudio_CreateSubmixVoice(e,&same,2,48000,0,1,&lateSends,nullptr)!=0&&!same);
    void* early=nullptr;CHECK(xaudio_CreateSubmixVoice(e,&early,2,48000,0,0,&lateSends,nullptr)==0&&early);
    SendDescriptor toEarly{0,early};Sends earlySends{1,&toEarly};
    CHECK(xaudio_SetOutputVoices(late,&earlySends)!=0&&xaudio_SetOutputVoices(late,&lateSends)!=0);
    xaudio_DestroyVoice(early);xaudio_DestroyVoice(late);
    // Destroying the submix drops the sends that point at it.
    xaudio_DestroyVoice(submix);
    xaudioRenderForTest(e,out,480);CHECK(near(out[200],0.25f)&&near(out[201],0.25f));
    xaudio_DestroyVoice(src);xaudio_DestroyVoice(direct);
    std::puts("OK: engine mixes without StartEngine, submix graph, explicit-target matrix, packed buffer and voice state, default 7.1 and quad fold-down, submix stages, submix teardown");
}
