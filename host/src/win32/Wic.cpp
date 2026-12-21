// windowscodecs' WIC for the game (title 0.94: it loads WindowsCodecs.dll for
// WICCreateImagingFactory_Proxy and decodes images from memory: a stream,
// CreateDecoderFromStream, the first frame, then CopyPixels or a format
// converter to one of its 32-bit formats). Images are decoded by stb_image
// (PNG, JPEG, BMP, TGA, GIF) into 32bpp RGBA; the converter gives RGBA, BGRA,
// BGRX and their premultiplied forms. The vtables are in wic_abi.c.
#include "WicAbi.h"
#include "Win32.h"
#include "../HostHeap.h"
#include "../guest_abi.h"
#include <algorithm>
#include <cmath>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

// stb_image, with the host heap (the title's malloc is small).
namespace {
void* stbRealloc(void* block,size_t old,size_t size) {
    void* fresh=azimuth::heapAlloc(size,16,false);
    if(fresh&&block)std::memcpy(fresh,block,old<size?old:size);
    if(block)azimuth::heapFree(block);
    return fresh;
}
}
#define STBI_MALLOC(size) azimuth::heapAlloc(size,16,false)
#define STBI_REALLOC_SIZED(block,old,size) stbRealloc(block,old,size)
#define STBI_FREE(block) azimuth::heapFree(block)
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_GIF
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../../third_party/stb/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#else
#pragma GCC diagnostic pop
#endif

using azimuth::win32::log;

namespace {
constexpr int32_t Ok=0,False=1,NotImplemented=int32_t(0x80004001),NoInterface=int32_t(0x80004002),Pointer=int32_t(0x80004003),
                  InvalidArgument=int32_t(0x80070057),
                  WrongState=int32_t(0x88982f04),UnknownImageFormat=int32_t(0x88982f07),NotInitialized=int32_t(0x88982f0c),
                  UnsupportedPixelFormat=int32_t(0x88982f80),ComponentNotFound=int32_t(0x88982f50);
struct Guid {uint32_t a;uint16_t b,c;uint8_t d[8];};
constexpr Guid Unknown{0x00000000,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}};
// The classes CoCreateInstance gives the factory for: CLSID_WICImagingFactory
// and CLSID_WICImagingFactory2 (the 1.0.2 engine, title 1.42).
constexpr Guid FactoryClasses[]={
    {0xcacaf262,0x9370,0x4615,{0xa1,0x3b,0x9f,0x55,0x39,0xda,0x4c,0x0a}},
    {0x317d06e8,0x5f24,0x433d,{0xbd,0xf7,0x79,0xce,0x68,0xd8,0xab,0xc2}},
};
constexpr Guid FactoryIds[]={
    {0xec5ec8a9,0xc395,0x4314,{0x9c,0x77,0x54,0xd7,0xa9,0x35,0xff,0x70}},   // IWICImagingFactory
};
constexpr Guid StreamIds[]={
    {0x135ff860,0x22b7,0x4ddf,{0xb0,0xf6,0x21,0x8f,0x4f,0x29,0x9a,0x43}},   // IWICStream
    {0x0000000c,0x0000,0x0000,{0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}},   // IStream
    {0x0c733a30,0x2a1c,0x11ce,{0xad,0xe5,0x00,0xaa,0x00,0x44,0x77,0x3d}},   // ISequentialStream
};
constexpr Guid DecoderId{0x9edde9e7,0x8dee,0x47ea,{0x99,0xdf,0xe6,0xfa,0xf2,0xed,0x44,0xbf}};
constexpr Guid SourceId{0x00000120,0xa8f2,0x4877,{0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}};
constexpr Guid FrameId{0x3b16811b,0x6a43,0x4ec9,{0xa8,0x13,0x3d,0x93,0x0c,0x13,0xb9,0x40}};
constexpr Guid ConverterId{0x00000301,0xa8f2,0x4877,{0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}};
// Pixel formats the host gives.
constexpr Guid Rgba{0xf5c7ad2d,0x6a8d,0x43dd,{0xa7,0xa8,0xa2,0x99,0x35,0x26,0x1a,0xe9}};
constexpr Guid Prgba{0x3cc4a650,0xa527,0x4d37,{0xa9,0x16,0x31,0x42,0xc7,0xeb,0xed,0xba}};
constexpr Guid Bgra{0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0f}};
constexpr Guid Pbgra{0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x10}};
constexpr Guid Bgrx{0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0e}};   // 32bppBGR
constexpr Guid Rgbx{0xd98c6b95,0x3efe,0x47d6,{0xbb,0x25,0xeb,0x17,0x48,0xab,0x0c,0xf1}};   // 32bppRGB
constexpr Guid Bgr24{0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0c}};  // 24bppBGR
constexpr Guid Rgb24{0x6fddc324,0x4e03,0x4bfe,{0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0d}};  // 24bppRGB
// The encoder's objects (title 1.59).
constexpr Guid BitmapId{0x00000121,0xa8f2,0x4877,{0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}};
constexpr Guid EncoderId{0x00000103,0xa8f2,0x4877,{0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}};
constexpr Guid FrameEncodeId{0x00000105,0xa8f2,0x4877,{0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}};
constexpr Guid OptionsId{0x22f55882,0x280b,0x11d0,{0xa8,0xa9,0x00,0xa0,0xc9,0x0c,0x20,0x04}};   // IPropertyBag2
// Containers, for GetContainerFormat.
constexpr Guid PngContainer{0x1b7cfaf4,0x713f,0x473c,{0xbb,0xcd,0x61,0x37,0x42,0x5f,0xae,0xaf}};
constexpr Guid JpegContainer{0x19e4a5aa,0x5662,0x4fc5,{0xa0,0xc0,0x17,0x58,0x02,0x8e,0x10,0x57}};
constexpr Guid BmpContainer{0x0af1d87e,0xfcfe,0x4188,{0xbd,0xeb,0xa7,0x90,0x64,0x71,0xcb,0xe3}};
constexpr Guid GifContainer{0x1f8a5601,0x7d4d,0x4cbd,{0x9c,0x82,0x1b,0xc8,0xd4,0xee,0xb9,0xa5}};
constexpr Guid TgaContainer{0x00000000,0x0000,0x0000,{0,0,0,0,0,0,0,0}};   // WIC has no TGA container: GUID_NULL

bool same(const void* a,const Guid& b){return !std::memcmp(a,&b,sizeof b);}
std::string text(const void* p) {
    Guid g;std::memcpy(&g,p,sizeof g);char s[40];
    std::snprintf(s,sizeof s,"{%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",g.a,g.b,g.c,g.d[0],g.d[1],g.d[2],g.d[3],g.d[4],g.d[5],g.d[6],g.d[7]);
    return s;
}
std::mutex reportLock;
std::set<std::string> reported;
void reportOnce(const std::string& line){std::lock_guard<std::mutex> guard(reportLock);if(reported.insert(line).second)log(line);}

// A decoded picture: rows of RGBA, top-down.
struct Picture {
    uint32_t width=0,height=0;std::vector<uint8_t> rgba;const Guid* container=&PngContainer;
};
// The pixel formats a source can give, and how one RGBA pixel becomes it.
enum class Out {Rgba,Prgba,Bgra,Pbgra,Bgrx,Rgbx,Bgr24,Rgb24};
bool outFormat(const void* id,Out& out) {
    if(same(id,Rgba))out=Out::Rgba;else if(same(id,Prgba))out=Out::Prgba;else if(same(id,Bgra))out=Out::Bgra;
    else if(same(id,Pbgra))out=Out::Pbgra;else if(same(id,Bgrx))out=Out::Bgrx;else if(same(id,Rgbx))out=Out::Rgbx;
    else if(same(id,Bgr24))out=Out::Bgr24;else if(same(id,Rgb24))out=Out::Rgb24;else return false;
    return true;
}
const Guid& formatId(Out o) {
    switch(o){case Out::Rgba:return Rgba;case Out::Prgba:return Prgba;case Out::Bgra:return Bgra;case Out::Pbgra:return Pbgra;case Out::Bgrx:return Bgrx;
              case Out::Bgr24:return Bgr24;case Out::Rgb24:return Rgb24;default:return Rgbx;}
}
uint32_t bytesOf(Out o){return o==Out::Bgr24||o==Out::Rgb24?3:4;}
bool swapped(Out o){return o==Out::Bgra||o==Out::Pbgra||o==Out::Bgrx||o==Out::Bgr24;}
// One RGBA pixel in format `o`.
void convert(const uint8_t* s,uint8_t* d,Out o) {
    uint8_t r=s[0],g=s[1],b=s[2],a=s[3];
    if(o==Out::Prgba||o==Out::Pbgra){r=uint8_t((r*a+127)/255);g=uint8_t((g*a+127)/255);b=uint8_t((b*a+127)/255);}
    bool swap=swapped(o);
    d[0]=swap?b:r;d[1]=g;d[2]=swap?r:b;
    if(bytesOf(o)==4)d[3]=(o==Out::Bgrx||o==Out::Rgbx)?255:a;
}
// One pixel in format `o` as RGBA (premultiplied ones taken as they are:
// the pictures encoded are opaque).
void toRgba(const uint8_t* s,uint8_t* d,Out o) {
    bool swap=swapped(o);
    d[0]=swap?s[2]:s[0];d[1]=s[1];d[2]=swap?s[0]:s[2];
    d[3]=bytesOf(o)==3||o==Out::Bgrx||o==Out::Rgbx?255:s[3];
}

// The COM layout: the vtable pointer first (no C++ virtual functions here).
struct Object {const void* const* vtable;std::atomic<uint32_t> references{1};};
// `writable`: a stream of its own memory, which grows as it is written
// (CreateStreamOnHGlobal, title 1.59); otherwise memory the caller keeps.
// `file`: InitializeFromFilename's file, written whole when committed or released.
struct Stream:Object {const uint8_t* data=nullptr;uint64_t size=0,at=0;bool ready=false,writable=false,dirty=false;std::vector<uint8_t> owned;std::string file;};
int32_t fileError(int code){return code==ENOENT?int32_t(0x80070002):code==ENOTDIR?int32_t(0x80070003):code==ENOSPC?int32_t(0x80070070):int32_t(0x80070005);}
int32_t flush(Stream* s) {
    if(s->file.empty()||!s->dirty)return 0;
    int fd=::open(s->file.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0666);
    if(fd<0)return fileError(errno);
    size_t done=0;
    while(done<s->size) {
        ssize_t n=::write(fd,s->owned.data()+done,size_t(s->size-done));
        if(n<=0){int code=errno;::close(fd);return fileError(code);}
        done+=size_t(n);
    }
    ::close(fd);s->dirty=false;return 0;
}
struct Decoder:Object {std::shared_ptr<Picture> picture;};
// A frame and a converter are both a picture seen in one pixel format.
struct Source:Object {std::shared_ptr<Picture> picture;Out format=Out::Rgba;};

Object* object(void* self){return static_cast<Object*>(self);}
bool isSource(void* p){
    return p&&(object(p)->vtable==guestWicFrameVtable||object(p)->vtable==guestWicConverterVtable||object(p)->vtable==guestWicBitmapVtable);
}
void destroyEncoderObject(Object* o);   // below
void destroy(Object* o) {
    auto v=o->vtable;
    if(v==guestWicStreamVtable){auto st=static_cast<Stream*>(o);flush(st);delete st;}
    else if(v==guestWicDecoderVtable)delete static_cast<Decoder*>(o);
    else if(v==guestWicFrameVtable||v==guestWicConverterVtable||v==guestWicBitmapVtable)delete static_cast<Source*>(o);
    else if(v==guestWicEncoderVtable||v==guestWicFrameEncodeVtable||v==guestWicOptionsVtable)destroyEncoderObject(o);
    else delete o;
}
bool supports(Object* o,const void* want) {
    if(same(want,Unknown))return true;
    auto v=o->vtable;
    if(v==guestWicFactoryVtable){for(auto& g:FactoryIds)if(same(want,g))return true;return false;}
    if(v==guestWicStreamVtable){for(auto& g:StreamIds)if(same(want,g))return true;return false;}
    if(v==guestWicDecoderVtable)return same(want,DecoderId);
    if(v==guestWicFrameVtable)return same(want,FrameId)||same(want,SourceId);
    if(v==guestWicBitmapVtable)return same(want,BitmapId)||same(want,SourceId);
    if(v==guestWicEncoderVtable)return same(want,EncoderId);
    if(v==guestWicFrameEncodeVtable)return same(want,FrameEncodeId);
    if(v==guestWicOptionsVtable)return same(want,OptionsId);
    return v==guestWicConverterVtable&&(same(want,ConverterId)||same(want,SourceId));
}

// Decodes what a stream holds (title 0.94: images from memory).
int32_t decode(Stream* s,std::shared_ptr<Picture>& out) {
    if(!s->ready)return NotInitialized;
    if(s->size>uint64_t(INT32_MAX))return UnknownImageFormat;
    int w=0,h=0,channels=0;
    uint8_t* pixels=stbi_load_from_memory(s->data,int(s->size),&w,&h,&channels,4);
    if(!pixels) {
        char magic[64];const uint8_t* m=s->data;
        std::snprintf(magic,sizeof magic,"%02x %02x %02x %02x %02x %02x %02x %02x",s->size>0?m[0]:0,s->size>1?m[1]:0,s->size>2?m[2]:0,
                      s->size>3?m[3]:0,s->size>4?m[4]:0,s->size>5?m[5]:0,s->size>6?m[6]:0,s->size>7?m[7]:0);
        static std::atomic<unsigned> reports{0};
        if(reports++<20)log("WIC: imagem de "+std::to_string(s->size)+" bytes nao decodificada ("+stbi_failure_reason()+"), inicio "+magic);
        return ComponentNotFound;
    }
    auto p=std::make_shared<Picture>();
    p->width=uint32_t(w);p->height=uint32_t(h);
    p->rgba.assign(pixels,pixels+size_t(w)*size_t(h)*4);
    stbi_image_free(pixels);
    const uint8_t* m=s->data;
    if(s->size>=2&&m[0]==0xff&&m[1]==0xd8)p->container=&JpegContainer;
    else if(s->size>=2&&m[0]=='B'&&m[1]=='M')p->container=&BmpContainer;
    else if(s->size>=3&&m[0]=='G'&&m[1]=='I'&&m[2]=='F')p->container=&GifContainer;
    else if(s->size>=4&&m[0]==0x89&&m[1]=='P')p->container=&PngContainer;
    else p->container=&TgaContainer;
    static std::atomic<unsigned> decoded{0};
    if(decoded++<10)log("WIC: imagem "+std::to_string(w)+"x"+std::to_string(h)+" decodificada ("+std::to_string(channels)+" canais, "+std::to_string(s->size)+" bytes)");
    out=p;return Ok;
}
}

// ---- Encoding (title 1.59) -------------------------------------------------
// The engine encodes pictures with WIC into a stream of CreateStreamOnHGlobal
// (Forza Horizon 3's modified cars: without it the game waited on "Saving"
// forever). Pictures are kept as RGBA rows and written as baseline JPEG
// (4:4:4, the standard tables), PNG (stored deflate) or BMP.
extern "C" uint32_t wic_Release(void* self);
namespace {
struct Bytes {
    std::vector<uint8_t> v;
    void byte(uint8_t b){v.push_back(b);}
    void be16(uint32_t x){byte(uint8_t(x>>8));byte(uint8_t(x));}
    void be32(uint32_t x){be16(x>>16);be16(x&0xffff);}
    void le16(uint32_t x){byte(uint8_t(x));byte(uint8_t(x>>8));}
    void le32(uint32_t x){le16(x&0xffff);le16(x>>16);}
    void put(const void* p,size_t n){auto b=static_cast<const uint8_t*>(p);v.insert(v.end(),b,b+n);}
};

// JPEG
const uint8_t ZigZag[64]={0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
                          35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63};
const uint8_t LumaQuant[64]={16,11,10,16,24,40,51,61,12,12,14,19,26,58,60,55,14,13,16,24,40,57,69,56,14,17,22,29,51,87,80,62,
                             18,22,37,56,68,109,103,77,24,35,55,64,81,104,113,92,49,64,78,87,103,121,120,101,72,92,95,98,112,100,103,99};
const uint8_t ChromaQuant[64]={17,18,24,47,99,99,99,99,18,21,26,66,99,99,99,99,24,26,56,99,99,99,99,99,47,66,99,99,99,99,99,99,
                               99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99,99};
const uint8_t DcLumaBits[16]={0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
const uint8_t DcChromaBits[16]={0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
const uint8_t DcValues[12]={0,1,2,3,4,5,6,7,8,9,10,11};
const uint8_t AcLumaBits[16]={0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
const uint8_t AcLumaValues[162]={
    0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xa1,0x08,
    0x23,0x42,0xb1,0xc1,0x15,0x52,0xd1,0xf0,0x24,0x33,0x62,0x72,0x82,0x09,0x0a,0x16,0x17,0x18,0x19,0x1a,0x25,0x26,0x27,0x28,
    0x29,0x2a,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,0x59,
    0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
    0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,0xb5,0xb6,
    0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,0xe1,0xe2,
    0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf1,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa};
const uint8_t AcChromaBits[16]={0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
const uint8_t AcChromaValues[162]={
    0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,
    0xa1,0xb1,0xc1,0x09,0x23,0x33,0x52,0xf0,0x15,0x62,0x72,0xd1,0x0a,0x16,0x24,0x34,0xe1,0x25,0xf1,0x17,0x18,0x19,0x1a,0x26,
    0x27,0x28,0x29,0x2a,0x35,0x36,0x37,0x38,0x39,0x3a,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4a,0x53,0x54,0x55,0x56,0x57,0x58,
    0x59,0x5a,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6a,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7a,0x82,0x83,0x84,0x85,0x86,0x87,
    0x88,0x89,0x8a,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9a,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xb2,0xb3,0xb4,
    0xb5,0xb6,0xb7,0xb8,0xb9,0xba,0xc2,0xc3,0xc4,0xc5,0xc6,0xc7,0xc8,0xc9,0xca,0xd2,0xd3,0xd4,0xd5,0xd6,0xd7,0xd8,0xd9,0xda,
    0xe2,0xe3,0xe4,0xe5,0xe6,0xe7,0xe8,0xe9,0xea,0xf2,0xf3,0xf4,0xf5,0xf6,0xf7,0xf8,0xf9,0xfa};
struct Huffman {uint16_t code[256]{};uint8_t size[256]{};};
Huffman huffman(const uint8_t* bits,const uint8_t* values) {
    Huffman h;uint32_t code=0;unsigned k=0;
    for(unsigned length=1;length<=16;++length) {
        for(unsigned n=0;n<bits[length-1];++n){h.code[values[k]]=uint16_t(code);h.size[values[k]]=uint8_t(length);++code;++k;}
        code<<=1;
    }
    return h;
}
struct BitWriter {
    Bytes& out;uint32_t buffer=0;int count=0;
    void put(uint32_t bits,int length) {
        buffer=(buffer<<length)|(bits&((1u<<length)-1));count+=length;
        while(count>=8) {
            uint8_t b=uint8_t(buffer>>(count-8));out.byte(b);if(b==0xff)out.byte(0);   // byte stuffing
            count-=8;
        }
    }
    void flush(){if(count>0)put(0x7f,7-((count-1)%8));}   // 1 bits to the byte's end
};
unsigned category(int value){unsigned n=0;for(unsigned a=unsigned(value<0?-value:value);a;a>>=1)++n;return n;}
void quantTable(const uint8_t* base,int quality,uint8_t* out) {
    int scale=quality<50?5000/quality:200-quality*2;
    for(int n=0;n<64;++n){int q=(base[n]*scale+50)/100;out[n]=uint8_t(q<1?1:q>255?255:q);}
}
// One 8x8 block of samples (level-shifted), DCT, quantized, entropy coded.
void encodeBlock(BitWriter& bits,const float* block,const uint8_t* quant,int& lastDc,const Huffman& dc,const Huffman& ac) {
    static float cosine[8][8];static bool ready=false;
    if(!ready){for(int x=0;x<8;++x)for(int u=0;u<8;++u)cosine[x][u]=float(std::cos((2*x+1)*u*3.14159265358979/16));ready=true;}
    float rows[64];
    for(int y=0;y<8;++y)for(int u=0;u<8;++u){float sum=0;for(int x=0;x<8;++x)sum+=block[y*8+x]*cosine[x][u];rows[y*8+u]=sum;}
    int coefficients[64];
    for(int v=0;v<8;++v)for(int u=0;u<8;++u) {
        float sum=0;for(int y=0;y<8;++y)sum+=rows[y*8+u]*cosine[y][v];
        float cu=u?1.0f:0.70710678f,cv=v?1.0f:0.70710678f;
        float value=0.25f*cu*cv*sum/float(quant[v*8+u]);
        coefficients[v*8+u]=int(std::lround(value));
    }
    int diff=coefficients[0]-lastDc;lastDc=coefficients[0];
    unsigned c=category(diff);
    bits.put(dc.code[c],dc.size[c]);
    if(c)bits.put(uint32_t(diff<0?diff+(1<<c)-1:diff),int(c));
    int run=0;
    for(int k=1;k<64;++k) {
        int value=coefficients[ZigZag[k]];
        if(!value){++run;continue;}
        while(run>15){bits.put(ac.code[0xf0],ac.size[0xf0]);run-=16;}
        unsigned s=category(value);unsigned symbol=unsigned(run<<4)|s;
        bits.put(ac.code[symbol],ac.size[symbol]);
        bits.put(uint32_t(value<0?value+(1<<s)-1:value),int(s));
        run=0;
    }
    if(run)bits.put(ac.code[0],ac.size[0]);   // EOB
}
void dht(Bytes& out,uint8_t id,const uint8_t* bits,const uint8_t* values,unsigned count){out.byte(id);out.put(bits,16);out.put(values,count);}
Bytes encodeJpeg(const Picture& p,float quality) {
    int q=int(std::lround(quality*100));q=q<1?1:q>100?100:q;
    uint8_t luma[64],chroma[64];quantTable(LumaQuant,q,luma);quantTable(ChromaQuant,q,chroma);
    Bytes out;
    out.be16(0xffd8);
    out.be16(0xffe0);out.be16(16);out.put("JFIF",5);out.byte(1);out.byte(1);out.byte(0);out.be16(1);out.be16(1);out.byte(0);out.byte(0);
    out.be16(0xffdb);out.be16(2+65*2);
    out.byte(0);for(int k=0;k<64;++k)out.byte(luma[ZigZag[k]]);
    out.byte(1);for(int k=0;k<64;++k)out.byte(chroma[ZigZag[k]]);
    out.be16(0xffc0);out.be16(17);out.byte(8);out.be16(p.height);out.be16(p.width);out.byte(3);
    out.byte(1);out.byte(0x11);out.byte(0);out.byte(2);out.byte(0x11);out.byte(1);out.byte(3);out.byte(0x11);out.byte(1);
    out.be16(0xffc4);out.be16(2+4*17+12+12+162+162);
    dht(out,0x00,DcLumaBits,DcValues,12);dht(out,0x10,AcLumaBits,AcLumaValues,162);
    dht(out,0x01,DcChromaBits,DcValues,12);dht(out,0x11,AcChromaBits,AcChromaValues,162);
    out.be16(0xffda);out.be16(12);out.byte(3);out.byte(1);out.byte(0x00);out.byte(2);out.byte(0x11);out.byte(3);out.byte(0x11);
    out.byte(0);out.byte(63);out.byte(0);
    static const Huffman dcLuma=huffman(DcLumaBits,DcValues),acLuma=huffman(AcLumaBits,AcLumaValues);
    static const Huffman dcChroma=huffman(DcChromaBits,DcValues),acChroma=huffman(AcChromaBits,AcChromaValues);
    BitWriter bits{out};
    int dcY=0,dcCb=0,dcCr=0;
    float y[64],cb[64],cr[64];
    for(uint32_t by=0;by<p.height;by+=8)for(uint32_t bx=0;bx<p.width;bx+=8) {
        for(int r=0;r<8;++r)for(int c=0;c<8;++c) {
            uint32_t px=std::min(bx+uint32_t(c),p.width-1),py=std::min(by+uint32_t(r),p.height-1);   // the edge repeated
            const uint8_t* s=p.rgba.data()+(size_t(py)*p.width+px)*4;
            float R=s[0],G=s[1],B=s[2];
            y[r*8+c]=0.299f*R+0.587f*G+0.114f*B-128;
            cb[r*8+c]=-0.168736f*R-0.331264f*G+0.5f*B;
            cr[r*8+c]=0.5f*R-0.418688f*G-0.081312f*B;
        }
        encodeBlock(bits,y,luma,dcY,dcLuma,acLuma);
        encodeBlock(bits,cb,chroma,dcCb,dcChroma,acChroma);
        encodeBlock(bits,cr,chroma,dcCr,dcChroma,acChroma);
    }
    bits.flush();
    out.be16(0xffd9);
    return out;
}

// PNG: filtered rows, deflate-compressed (title 1.60; stored blocks in 1.59).
uint32_t crc32(const uint8_t* p,size_t n,uint32_t crc=0) {
    static uint32_t table[256];static bool ready=false;
    if(!ready){for(uint32_t i=0;i<256;++i){uint32_t c=i;for(int k=0;k<8;++k)c=c&1?0xedb88320u^(c>>1):c>>1;table[i]=c;}ready=true;}
    crc=~crc;for(size_t i=0;i<n;++i)crc=table[(crc^p[i])&0xff]^(crc>>8);return ~crc;
}
void chunk(Bytes& out,const char* type,const Bytes& data) {
    out.be32(uint32_t(data.v.size()));
    size_t start=out.v.size();out.put(type,4);out.put(data.v.data(),data.v.size());
    out.be32(crc32(out.v.data()+start,out.v.size()-start));
}
// Deflate (RFC 1951) with the fixed Huffman codes and LZ77 over a 32 KiB
// window (title 1.60: the stored blocks of 1.59 made each car's picture
// 1.5 MB in Forza Horizon 3's saves).
struct DeflateBits {
    Bytes& out;uint32_t buffer=0;int count=0;
    void put(uint32_t bits,int length){buffer|=bits<<count;count+=length;while(count>=8){out.byte(uint8_t(buffer));buffer>>=8;count-=8;}}
    // Huffman codes go most significant bit first.
    void code(uint32_t bits,int length){uint32_t r=0;for(int n=0;n<length;++n)r|=((bits>>n)&1)<<(length-1-n);put(r,length);}
    void flush(){if(count)out.byte(uint8_t(buffer));buffer=0;count=0;}
};
void literal(DeflateBits& bits,unsigned symbol) {
    if(symbol<144)bits.code(0x30+symbol,8);
    else if(symbol<256)bits.code(0x190+symbol-144,9);
    else if(symbol<280)bits.code(symbol-256,7);
    else bits.code(0xc0+symbol-280,8);
}
const uint16_t LengthBase[29]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
const uint8_t LengthExtra[29]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
const uint16_t DistanceBase[30]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
const uint8_t DistanceExtra[30]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
void match(DeflateBits& bits,unsigned length,unsigned distance) {
    unsigned l=28;while(LengthBase[l]>length)--l;
    literal(bits,257+l);
    if(LengthExtra[l])bits.put(length-LengthBase[l],LengthExtra[l]);
    unsigned d=29;while(DistanceBase[d]>distance)--d;
    bits.code(d,5);
    if(DistanceExtra[d])bits.put(distance-DistanceBase[d],DistanceExtra[d]);
}
// A zlib stream (RFC 1950) of `data`.
void zlib(Bytes& out,const std::vector<uint8_t>& data) {
    out.byte(0x78);out.byte(0x9c);
    DeflateBits bits{out};
    bits.put(1,1);bits.put(1,2);   // the last block, fixed codes
    constexpr unsigned HashBits=15,Window=32768,MaxChain=48;
    std::vector<int32_t> head(size_t(1)<<HashBits,-1),previous(Window,-1);
    auto hash=[&](size_t at){return ((uint32_t(data[at])<<10)^(uint32_t(data[at+1])<<5)^data[at+2])&((1u<<HashBits)-1);};
    auto insert=[&](size_t at){if(at+2<data.size()){auto h=hash(at);previous[at%Window]=head[h];head[h]=int32_t(at);}};
    size_t at=0,n=data.size();
    while(at<n) {
        unsigned best=0,distance=0;
        if(at+2<n) {
            int32_t candidate=head[hash(at)];
            for(unsigned chain=0;candidate>=0&&chain<MaxChain&&at-size_t(candidate)<=Window-1;++chain) {
                size_t c=size_t(candidate);unsigned length=0,limit=unsigned(std::min<size_t>(258,n-at));
                while(length<limit&&data[c+length]==data[at+length])++length;
                if(length>best){best=length;distance=unsigned(at-c);if(length==limit)break;}
                int32_t next=previous[c%Window];
                if(next>=candidate)break;   // the slot was reused: older than the window
                candidate=next;
            }
        }
        if(best>=3) {
            match(bits,best,distance);
            for(unsigned k=0;k<best;++k)insert(at+k);
            at+=best;
        }else{literal(bits,data[at]);insert(at);++at;}
    }
    literal(bits,256);
    bits.flush();
    uint32_t a=1,b=0;
    for(auto c:data){a=(a+c)%65521;b=(b+a)%65521;}
    out.be32((b<<16)|a);
}
// The PNG row filters: each row takes the one with the smallest sum of
// absolute differences, as libpng's heuristic does.
uint8_t paeth(int a,int b,int c){int p=a+b-c,pa=std::abs(p-a),pb=std::abs(p-b),pc=std::abs(p-c);return uint8_t(pa<=pb&&pa<=pc?a:pb<=pc?b:c);}
void filterRows(const Picture& p,std::vector<uint8_t>& raw) {
    size_t stride=size_t(p.width)*4;
    std::vector<uint8_t> trial(stride),best(stride);
    raw.reserve((stride+1)*p.height);
    for(uint32_t row=0;row<p.height;++row) {
        const uint8_t* line=p.rgba.data()+row*stride;
        const uint8_t* above=row?line-stride:nullptr;
        unsigned bestKind=0;uint64_t bestCost=~uint64_t(0);
        for(unsigned kind=0;kind<5;++kind) {
            uint64_t cost=0;
            for(size_t i=0;i<stride;++i) {
                int a=i>=4?line[i-4]:0,b=above?above[i]:0,c=(above&&i>=4)?above[i-4]:0;
                int predicted=kind==0?0:kind==1?a:kind==2?b:kind==3?(a+b)/2:paeth(a,b,c);
                trial[i]=uint8_t(line[i]-predicted);
                cost+=uint64_t(std::abs(int(int8_t(trial[i]))));
            }
            if(cost<bestCost){bestCost=cost;bestKind=kind;best.swap(trial);}
        }
        raw.push_back(uint8_t(bestKind));raw.insert(raw.end(),best.begin(),best.end());
    }
}
Bytes encodePng(const Picture& p) {
    Bytes out;const uint8_t signature[8]={0x89,'P','N','G',0x0d,0x0a,0x1a,0x0a};out.put(signature,8);
    Bytes header;header.be32(p.width);header.be32(p.height);header.byte(8);header.byte(6);header.byte(0);header.byte(0);header.byte(0);
    chunk(out,"IHDR",header);
    std::vector<uint8_t> raw;filterRows(p,raw);
    Bytes z;zlib(z,raw);
    chunk(out,"IDAT",z);
    chunk(out,"IEND",Bytes{});
    return out;
}
// BMP, 32 bits BGRA, bottom-up.
Bytes encodeBmp(const Picture& p) {
    Bytes out;uint32_t image=p.width*p.height*4;
    out.put("BM",2);out.le32(54+image);out.le32(0);out.le32(54);
    out.le32(40);out.le32(p.width);out.le32(p.height);out.le16(1);out.le16(32);out.le32(0);out.le32(image);out.le32(2835);out.le32(2835);out.le32(0);out.le32(0);
    for(uint32_t row=p.height;row-->0;)for(uint32_t col=0;col<p.width;++col) {
        auto s=p.rgba.data()+(size_t(row)*p.width+col)*4;out.byte(s[2]);out.byte(s[1]);out.byte(s[0]);out.byte(s[3]);
    }
    return out;
}

struct FrameEncode;
struct Encoder:Object {
    const Guid* container=&JpegContainer;void* stream=nullptr;bool hostStream=false;
    std::vector<uint8_t> encoded;bool framed=false,committed=false;
};
struct FrameEncode:Object {
    Encoder* encoder=nullptr;Picture picture;Out format=Out::Bgra;bool sized=false,formatted=false,committed=false;
    uint32_t rows=0;float quality=0.9f;
};
struct Options:Object {FrameEncode* frame=nullptr;};
// COM calls into a Windows object (a stream or a source the game made).
uint64_t comCall(void* self,unsigned slot,uint64_t a=0,uint64_t b=0,uint64_t c=0,uint64_t d=0,uint64_t e=0) {
    auto vtable=*static_cast<void* const* const*>(self);
    return guestCall8(vtable[slot],uint64_t(reinterpret_cast<uintptr_t>(self)),a,b,c,d,e,0,0);
}
void addRef(void* o,bool host){if(host)++object(o)->references;else comCall(o,1);}
void release(void* o,bool host){if(host)wic_Release(o);else comCall(o,2);}
// Writes `size` bytes at the stream's position, growing it.
int32_t streamWrite(Stream* s,const void* data,uint64_t size) {
    if(!s->writable)return int32_t(0x80030005);   // STG_E_ACCESSDENIED
    if(s->at+size>s->owned.size())s->owned.resize(size_t(s->at+size));
    if(size)std::memcpy(s->owned.data()+s->at,data,size_t(size));
    s->at+=size;s->data=s->owned.data();s->size=std::max<uint64_t>(s->size,s->at);s->dirty=true;
    return Ok;
}
void destroyEncoderObject(Object* o) {
    auto v=o->vtable;
    if(v==guestWicEncoderVtable) {
        auto e=static_cast<Encoder*>(o);
        if(e->stream)release(e->stream,e->hostStream);
        delete e;
    }else if(v==guestWicFrameEncodeVtable) {
        auto f=static_cast<FrameEncode*>(o);
        if(f->encoder)wic_Release(f->encoder);
        delete f;
    }else {
        auto b=static_cast<Options*>(o);
        if(b->frame)wic_Release(b->frame);
        delete b;
    }
}
}

extern "C" {
// windowscodecs' exported entry point: the factory.
int32_t win_WICCreateImagingFactory_Proxy(uint32_t,void** factory) {
    if(!factory)return Pointer;
    auto f=new Object;f->vtable=guestWicFactoryVtable;
    *factory=f;
    reportOnce("WIC: fabrica criada (PNG, JPEG, BMP, TGA e GIF pelo stb_image)");
    return Ok;
}
int32_t wicMissing(const char* object,uint32_t slot) {
    reportOnce(std::string("WIC: metodo ")+object+" #"+std::to_string(slot)+" ainda sem implementacao (E_NOTIMPL)");
    return NotImplemented;
}
int32_t wic_QueryInterface(void* self,const void* want,void** out) {
    if(!out)return Pointer;
    *out=nullptr;
    if(!want)return Pointer;
    auto o=object(self);
    if(!supports(o,want)){reportOnce("WIC: objeto sem a interface "+text(want));return NoInterface;}
    ++o->references;*out=o;return Ok;
}
uint32_t wic_AddRef(void* self){return ++object(self)->references;}
uint32_t wic_Release(void* self) {
    auto o=object(self);
    uint32_t left=--o->references;
    if(!left)destroy(o);
    return left;
}

// IWICImagingFactory
int32_t wic_CreateStream(void*,void** stream) {
    if(!stream)return Pointer;
    auto s=new Stream;s->vtable=guestWicStreamVtable;*stream=s;return Ok;
}
int32_t wic_CreateDecoderFromStream(void*,void* stream,const void*,uint32_t,void** decoder) {
    if(!decoder)return Pointer;
    *decoder=nullptr;
    if(!stream)return InvalidArgument;
    if(object(stream)->vtable!=guestWicStreamVtable){reportOnce("WIC: CreateDecoderFromStream de um IStream que nao e do host");return ComponentNotFound;}
    std::shared_ptr<Picture> picture;
    if(int32_t result=decode(static_cast<Stream*>(stream),picture);result<0)return result;
    auto d=new Decoder;d->vtable=guestWicDecoderVtable;d->picture=picture;
    *decoder=d;return Ok;
}
// The 1.0.2 engine's images from files (data\bin\azimuth-mark.png): the
// whole file read into a stream the decoder owns.
int32_t wic_CreateDecoderFromFilename(void*,const uint16_t* name,const void*,uint32_t,uint32_t,void** decoder) {
    if(!decoder)return Pointer;
    *decoder=nullptr;
    if(!name)return InvalidArgument;
    auto guest=azimuth::win32::fullPath(azimuth::win32::fromGuest(name));
    auto host=azimuth::win32::hostPath(guest);
    int fd=host.empty()?-1: ::open(host.c_str(),O_RDONLY);
    if(fd<0) {
        int code=errno;
        log("WIC: CreateDecoderFromFilename de "+azimuth::win32::utf8(reinterpret_cast<const uint16_t*>(guest.data()),guest.size())+": arquivo nao abriu (errno "+std::to_string(code)+")");
        return code==ENOENT?int32_t(0x80070002):int32_t(0x80070005);
    }
    Stream file;file.vtable=guestWicStreamVtable;
    uint8_t chunk[65536];
    for(ssize_t n;(n=::read(fd,chunk,sizeof chunk))>0;)file.owned.insert(file.owned.end(),chunk,chunk+n);
    ::close(fd);
    file.data=file.owned.data();file.size=file.owned.size();file.ready=true;
    std::shared_ptr<Picture> picture;
    if(int32_t result=decode(&file,picture);result<0)return result;
    auto d=new Decoder;d->vtable=guestWicDecoderVtable;d->picture=picture;
    *decoder=d;return Ok;
}
int32_t wic_CreateFormatConverter(void*,void** converter) {
    if(!converter)return Pointer;
    auto c=new Source;c->vtable=guestWicConverterVtable;*converter=c;return Ok;
}

// IWICStream over memory the caller keeps.
int32_t wic_InitializeFromMemory(void* self,uint8_t* data,uint32_t size) {
    auto s=static_cast<Stream*>(self);
    if(!data)return InvalidArgument;
    if(s->ready)return WrongState;
    s->data=data;s->size=size;s->at=0;s->ready=true;return Ok;
}
// IWICStream over a file (the launcher's copies of a game's pictures,
// data\titles\<title>\art: splash.jpg and tile.png). Read: the whole file;
// write: created now, its bytes written on Commit or the last Release.
int32_t wic_InitializeFromFilename(void* self,const uint16_t* name,uint32_t access) {
    auto s=static_cast<Stream*>(self);
    if(!name)return InvalidArgument;
    if(s->ready)return WrongState;
    auto guest=azimuth::win32::fullPath(azimuth::win32::fromGuest(name));
    auto host=azimuth::win32::hostPath(guest);
    auto shown=[&]{return azimuth::win32::utf8(reinterpret_cast<const uint16_t*>(guest.data()),guest.size());};
    bool write=access&0x40000000;   // GENERIC_WRITE
    int fd=host.empty()?-1: write? ::open(host.c_str(),O_WRONLY|O_CREAT|O_TRUNC,0666): ::open(host.c_str(),O_RDONLY);
    if(fd<0) {
        int code=host.empty()?ENOENT:errno;
        log("WIC: InitializeFromFilename de "+shown()+(write?" para gravar":"")+": arquivo nao abriu (errno "+std::to_string(code)+")");
        return write&&code==ENOENT?int32_t(0x80070003):fileError(code);   // the folder is missing
    }
    if(write){s->file=host;s->writable=true;}
    else {
        uint8_t chunk[65536];
        for(ssize_t n;(n=::read(fd,chunk,sizeof chunk))>0;)s->owned.insert(s->owned.end(),chunk,chunk+n);
        s->data=s->owned.data();s->size=s->owned.size();
    }
    ::close(fd);
    s->at=0;s->ready=true;
    return Ok;
}
int32_t wic_StreamRead(void* self,void* data,uint32_t size,uint32_t* done) {
    auto s=static_cast<Stream*>(self);
    if(!data)return Pointer;
    if(!s->ready)return NotInitialized;
    uint64_t n=s->at<s->size?std::min<uint64_t>(size,s->size-s->at):0;
    std::memcpy(data,s->data+s->at,size_t(n));s->at+=n;
    if(done)*done=uint32_t(n);
    return n==size?Ok:False;
}
int32_t wic_StreamSeek(void* self,int64_t move,uint32_t origin,uint64_t* position) {
    auto s=static_cast<Stream*>(self);
    if(!s->ready)return NotInitialized;
    int64_t base=origin==0?0:origin==1?int64_t(s->at):origin==2?int64_t(s->size):-1;
    if(base<0||base+move<0)return InvalidArgument;
    s->at=uint64_t(base+move);
    if(position)*position=s->at;
    return Ok;
}
// STATSTG: pwcsName, type, cbSize at 16.
int32_t wic_StreamStat(void* self,void* stat,uint32_t) {
    auto s=static_cast<Stream*>(self);
    if(!stat)return Pointer;
    std::memset(stat,0,80);
    uint32_t type=2;std::memcpy(static_cast<uint8_t*>(stat)+8,&type,4);   // STGTY_STREAM
    std::memcpy(static_cast<uint8_t*>(stat)+16,&s->size,8);
    return Ok;
}

// IWICBitmapDecoder: one frame.
int32_t wic_QueryCapability(void*,void*,uint32_t* capability){if(!capability)return Pointer;*capability=0x4;return Ok;}   // CanDecodeAllImages
int32_t wic_DecoderInitialize(void* self,void* stream,uint32_t) {
    auto d=static_cast<Decoder*>(self);
    if(d->picture)return WrongState;
    if(!stream||object(stream)->vtable!=guestWicStreamVtable)return InvalidArgument;
    return decode(static_cast<Stream*>(stream),d->picture);
}
int32_t wic_GetContainerFormat(void* self,void* format) {
    auto d=static_cast<Decoder*>(self);
    if(!format)return Pointer;
    if(!d->picture)return NotInitialized;
    std::memcpy(format,d->picture->container,16);return Ok;
}
int32_t wic_DecoderGetColorContexts(void*,uint32_t,void**,uint32_t* actual){if(!actual)return Pointer;*actual=0;return Ok;}
int32_t wic_GetFrameCount(void* self,uint32_t* count) {
    if(!count)return Pointer;
    *count=static_cast<Decoder*>(self)->picture?1:0;return Ok;
}
int32_t wic_GetFrame(void* self,uint32_t index,void** frame) {
    if(!frame)return Pointer;
    *frame=nullptr;
    auto d=static_cast<Decoder*>(self);
    if(!d->picture)return NotInitialized;
    if(index!=0)return InvalidArgument;
    auto f=new Source;f->vtable=guestWicFrameVtable;f->picture=d->picture;f->format=Out::Rgba;
    *frame=f;return Ok;
}

// IWICBitmapSource (frame and converter)
int32_t wic_GetSize(void* self,uint32_t* width,uint32_t* height) {
    auto s=static_cast<Source*>(self);
    if(!width||!height)return Pointer;
    if(!s->picture)return NotInitialized;
    *width=s->picture->width;*height=s->picture->height;return Ok;
}
int32_t wic_GetPixelFormat(void* self,void* format) {
    auto s=static_cast<Source*>(self);
    if(!format)return Pointer;
    if(!s->picture)return NotInitialized;
    std::memcpy(format,&formatId(s->format),16);return Ok;
}
int32_t wic_GetResolution(void*,double* x,double* y){if(!x||!y)return Pointer;*x=96;*y=96;return Ok;}
// WICRect: X, Y, Width, Height (INT).
int32_t wic_CopyPixels(void* self,const void* rect,uint32_t stride,uint32_t size,uint8_t* buffer) {
    auto s=static_cast<Source*>(self);
    if(!buffer)return Pointer;
    if(!s->picture)return NotInitialized;
    auto& p=*s->picture;
    int32_t x=0,y=0,w=int32_t(p.width),h=int32_t(p.height);
    if(rect){int32_t r[4];std::memcpy(r,rect,16);x=r[0];y=r[1];w=r[2];h=r[3];}
    if(x<0||y<0||w<0||h<0||uint32_t(x+w)>p.width||uint32_t(y+h)>p.height)return InvalidArgument;
    uint32_t bytes=bytesOf(s->format);
    if(stride<uint32_t(w)*bytes||(h&&uint64_t(stride)*uint64_t(h-1)+uint64_t(w)*bytes>size))return InvalidArgument;
    for(int32_t row=0;row<h;++row) {
        const uint8_t* from=p.rgba.data()+(size_t(y+row)*p.width+size_t(x))*4;
        uint8_t* to=buffer+size_t(row)*stride;
        if(s->format==Out::Rgba)std::memcpy(to,from,size_t(w)*4);
        else for(int32_t col=0;col<w;++col)convert(from+4*col,to+bytes*col,s->format);
    }
    return Ok;
}
int32_t wic_FrameGetColorContexts(void*,uint32_t,void**,uint32_t* actual){if(!actual)return Pointer;*actual=0;return Ok;}

// IWICFormatConverter: a source of the host's in another of its formats.
int32_t wic_ConverterInitialize(void* self,void* source,const void* format,uint32_t,void*,double,uint32_t) {
    auto c=static_cast<Source*>(self);
    if(!source||!format)return InvalidArgument;
    if(c->picture)return WrongState;
    if(!isSource(source)){reportOnce("WIC: conversor sobre uma fonte que nao e do host");return UnsupportedPixelFormat;}
    Out out;
    if(!outFormat(format,out)){reportOnce("WIC: conversao para "+text(format)+" nao suportada");return UnsupportedPixelFormat;}
    c->picture=static_cast<Source*>(source)->picture;c->format=out;
    return c->picture?Ok:NotInitialized;
}
int32_t wic_CanConvert(void*,const void* from,const void* to,int32_t* can) {
    if(!from||!to||!can)return Pointer;
    Out a,b;*can=outFormat(from,a)&&outFormat(to,b);return Ok;
}
// CoCreateInstance's WIC classes (Misc.cpp): `known` says the class is one.
int32_t createWicFactory(const void* id,const void* want,void** out,bool& known) {
    known=false;
    if(!id)return 0;
    for(auto& g:FactoryClasses)if(same(id,g))known=true;
    if(!known)return 0;
    if(!out)return Pointer;
    *out=nullptr;
    void* factory;
    win_WICCreateImagingFactory_Proxy(0,&factory);
    int32_t result=wic_QueryInterface(factory,want,out);
    wic_Release(factory);
    return result;
}

// ---- Writable streams, bitmaps from memory and encoders (title 1.59) ------
// CreateStreamOnHGlobal(NULL, ...): a stream of its own memory (Misc.cpp).
int32_t wicCreateMemoryStream(void** stream) {
    if(!stream)return Pointer;
    auto s=new Stream;s->vtable=guestWicStreamVtable;s->ready=true;s->writable=true;
    *stream=s;return Ok;
}
int32_t wic_StreamWrite(void* self,const void* data,uint32_t size,uint32_t* done) {
    auto s=static_cast<Stream*>(self);
    if(done)*done=0;
    if(!data)return Pointer;
    if(!s->ready)return NotInitialized;
    int32_t result=streamWrite(s,data,size);
    if(result==Ok&&done)*done=size;
    return result;
}
int32_t wic_StreamSetSize(void* self,uint64_t size) {
    auto s=static_cast<Stream*>(self);
    if(!s->writable)return int32_t(0x80030005);
    s->owned.resize(size_t(size));s->data=s->owned.data();s->size=size;s->dirty=true;
    return Ok;
}
int32_t wic_StreamCopyTo(void* self,void* to,uint64_t size,uint64_t* read,uint64_t* written) {
    auto s=static_cast<Stream*>(self);
    if(read)*read=0;
    if(written)*written=0;
    if(!to)return Pointer;
    if(!s->ready)return NotInitialized;
    uint64_t n=s->at<s->size?std::min<uint64_t>(size,s->size-s->at):0;
    std::vector<uint8_t> copy(s->data+s->at,s->data+s->at+n);   // `to` may be this very stream
    s->at+=n;
    int32_t result=Ok;
    if(object(to)->vtable==guestWicStreamVtable)result=streamWrite(static_cast<Stream*>(to),copy.data(),n);
    else {
        uint32_t done=0;
        result=int32_t(comCall(to,4,uint64_t(reinterpret_cast<uintptr_t>(copy.data())),n,uint64_t(reinterpret_cast<uintptr_t>(&done))));
    }
    if(read)*read=n;
    if(written&&result>=0)*written=n;
    return result;
}
int32_t wic_StreamCommit(void* self,uint32_t){return flush(static_cast<Stream*>(self));}
int32_t wic_StreamRevert(void*){return Ok;}
int32_t wic_StreamClone(void* self,void** clone) {
    if(!clone)return Pointer;
    auto s=static_cast<Stream*>(self);
    auto c=new Stream;c->vtable=guestWicStreamVtable;c->ready=s->ready;c->writable=s->writable;c->at=s->at;
    if(s->writable){c->owned=s->owned;c->data=c->owned.data();c->size=s->size;}
    else{c->data=s->data;c->size=s->size;}
    *clone=c;return Ok;
}

// IWICImagingFactory::CreateBitmapFromMemory: the pixels copied.
int32_t wic_CreateBitmapFromMemory(void*,uint32_t width,uint32_t height,const void* format,uint32_t stride,uint32_t size,const uint8_t* pixels,void** bitmap) {
    if(!bitmap)return Pointer;
    *bitmap=nullptr;
    if(!format||!pixels||!width||!height)return InvalidArgument;
    Out in;
    if(!outFormat(format,in)){reportOnce("WIC: CreateBitmapFromMemory em "+text(format)+" nao suportado");return UnsupportedPixelFormat;}
    if(stride<width*bytesOf(in)||uint64_t(stride)*(height-1)+uint64_t(width)*bytesOf(in)>size)return InvalidArgument;
    auto p=std::make_shared<Picture>();
    p->width=width;p->height=height;p->rgba.resize(size_t(width)*height*4);
    for(uint32_t row=0;row<height;++row)for(uint32_t col=0;col<width;++col)
        toRgba(pixels+size_t(row)*stride+size_t(col)*bytesOf(in),p->rgba.data()+(size_t(row)*width+col)*4,in);
    auto b=new Source;b->vtable=guestWicBitmapVtable;b->picture=p;b->format=in;
    *bitmap=b;return Ok;
}
int32_t wic_BitmapSetResolution(void*,double,double){return Ok;}

// IWICImagingFactory::CreateEncoder
int32_t wic_CreateEncoder(void*,const void* container,const void*,void** encoder) {
    if(!encoder)return Pointer;
    *encoder=nullptr;
    if(!container)return InvalidArgument;
    const Guid* kind=same(container,JpegContainer)?&JpegContainer:same(container,PngContainer)?&PngContainer:same(container,BmpContainer)?&BmpContainer:nullptr;
    if(!kind){reportOnce("WIC: codificador para "+text(container)+" nao disponivel");return ComponentNotFound;}
    auto e=new Encoder;e->vtable=guestWicEncoderVtable;e->container=kind;
    *encoder=e;return Ok;
}
int32_t wic_EncoderInitialize(void* self,void* stream,uint32_t) {
    auto e=static_cast<Encoder*>(self);
    if(!stream)return InvalidArgument;
    if(e->stream)return WrongState;
    e->hostStream=object(stream)->vtable==guestWicStreamVtable;
    addRef(stream,e->hostStream);e->stream=stream;
    return Ok;
}
int32_t wic_EncoderGetContainerFormat(void* self,void* format) {
    if(!format)return Pointer;
    std::memcpy(format,static_cast<Encoder*>(self)->container,16);return Ok;
}
int32_t wic_EncoderSetColorContexts(void*,uint32_t,void**){return Ok;}
int32_t wic_CreateNewFrame(void* self,void** frame,void** options) {
    auto e=static_cast<Encoder*>(self);
    if(!frame)return Pointer;
    *frame=nullptr;
    if(options)*options=nullptr;
    if(!e->stream)return NotInitialized;
    if(e->framed&&e->container!=&PngContainer&&e->container!=&BmpContainer)return WrongState;
    if(e->framed)return WrongState;   // one frame per picture here
    auto f=new FrameEncode;f->vtable=guestWicFrameEncodeVtable;f->encoder=e;++e->references;
    f->format=e->container==&JpegContainer?Out::Bgr24:Out::Bgra;
    if(options) {
        auto b=new Options;b->vtable=guestWicOptionsVtable;b->frame=f;++f->references;
        *options=b;
    }
    e->framed=true;*frame=f;return Ok;
}
int32_t wic_EncoderCommit(void* self) {
    auto e=static_cast<Encoder*>(self);
    if(!e->stream)return NotInitialized;
    if(e->committed)return WrongState;
    if(e->encoded.empty())return WrongState;   // its frame was not committed
    int32_t result;
    if(e->hostStream)result=streamWrite(static_cast<Stream*>(e->stream),e->encoded.data(),e->encoded.size());
    else {
        uint32_t done=0;
        result=int32_t(comCall(e->stream,4,uint64_t(reinterpret_cast<uintptr_t>(e->encoded.data())),e->encoded.size(),uint64_t(reinterpret_cast<uintptr_t>(&done))));
    }
    if(result<0){log("WIC: gravar a imagem codificada no stream falhou ("+std::to_string(result)+")");return result;}
    e->committed=true;
    return Ok;
}

// IPropertyBag2::Write: ImageQuality (VT_R4) is kept, the rest accepted.
// PROPBAG2 is 40 bytes with the name at 16; VARIANT is 24 with the value at 8.
int32_t wic_OptionsWrite(void* self,uint32_t count,const void* properties,const void* values) {
    auto b=static_cast<Options*>(self);
    if(!properties||!values)return Pointer;
    for(uint32_t n=0;n<count;++n) {
        const uint8_t* property=static_cast<const uint8_t*>(properties)+40*n;
        const uint8_t* value=static_cast<const uint8_t*>(values)+24*n;
        const uint16_t* name;std::memcpy(&name,property+16,8);
        uint16_t type;std::memcpy(&type,value,2);
        std::string key=name?azimuth::win32::utf8(name,azimuth::win32::length(name)):std::string();
        if(key=="ImageQuality"&&type==4){float q;std::memcpy(&q,value+8,4);if(q>=0&&q<=1&&b->frame)b->frame->quality=q;}
        else reportOnce("WIC: opcao do codificador "+key+" (tipo "+std::to_string(type)+") ignorada");
    }
    return Ok;
}
int32_t wic_OptionsCount(void*,uint32_t* count){if(!count)return Pointer;*count=0;return Ok;}

// IWICBitmapFrameEncode
int32_t wic_FrameEncodeInitialize(void*,void*){return Ok;}
int32_t wic_FrameSetSize(void* self,uint32_t width,uint32_t height) {
    auto f=static_cast<FrameEncode*>(self);
    if(!width||!height||width>65535||height>65535)return InvalidArgument;
    if(f->rows)return WrongState;
    f->picture.width=width;f->picture.height=height;f->picture.rgba.assign(size_t(width)*height*4,255);f->sized=true;
    return Ok;
}
int32_t wic_FrameSetResolution(void*,double,double){return Ok;}
// The format asked for is kept when the host reads it; otherwise the
// encoder's own (24bppBGR for JPEG, 32bppBGRA for PNG and BMP) is answered.
int32_t wic_FrameSetPixelFormat(void* self,void* format) {
    auto f=static_cast<FrameEncode*>(self);
    if(!format)return Pointer;
    Out asked;
    if(outFormat(format,asked))f->format=asked;
    else{reportOnce("WIC: codificador com formato "+text(format)+": respondido o proprio");std::memcpy(format,&formatId(f->format),16);}
    f->formatted=true;
    return Ok;
}
int32_t wic_FrameSetColorContexts(void*,uint32_t,void**){return Ok;}
int32_t wic_WritePixels(void* self,uint32_t lines,uint32_t stride,uint32_t size,const uint8_t* pixels) {
    auto f=static_cast<FrameEncode*>(self);
    if(!pixels)return Pointer;
    if(!f->sized)return WrongState;
    auto& p=f->picture;uint32_t bytes=bytesOf(f->format);
    if(f->rows+lines>p.height||stride<p.width*bytes||(lines&&uint64_t(stride)*(lines-1)+uint64_t(p.width)*bytes>size))return InvalidArgument;
    for(uint32_t row=0;row<lines;++row)for(uint32_t col=0;col<p.width;++col)
        toRgba(pixels+size_t(row)*stride+size_t(col)*bytes,p.rgba.data()+(size_t(f->rows+row)*p.width+col)*4,f->format);
    f->rows+=lines;
    return Ok;
}
// From a source of the host (its RGBA) or of the game (its CopyPixels).
int32_t wic_WriteSource(void* self,void* source,const void* rect) {
    auto f=static_cast<FrameEncode*>(self);
    if(!source)return InvalidArgument;
    uint32_t width=0,height=0;
    bool host=isSource(source);
    if(host){auto s=static_cast<Source*>(source);if(!s->picture)return NotInitialized;width=s->picture->width;height=s->picture->height;}
    else if(int32_t r=int32_t(comCall(source,3,uint64_t(reinterpret_cast<uintptr_t>(&width)),uint64_t(reinterpret_cast<uintptr_t>(&height))));r<0)return r;
    int32_t x=0,y=0,w=int32_t(width),h=int32_t(height);
    if(rect){int32_t r[4];std::memcpy(r,rect,16);x=r[0];y=r[1];w=r[2];h=r[3];}
    if(x<0||y<0||w<=0||h<=0||uint32_t(x+w)>width||uint32_t(y+h)>height)return InvalidArgument;
    if(!f->sized&&wic_FrameSetSize(self,uint32_t(w),uint32_t(h))<0)return InvalidArgument;
    auto& p=f->picture;
    if(uint32_t(w)!=p.width||f->rows+uint32_t(h)>p.height)return InvalidArgument;
    if(host) {
        auto& from=*static_cast<Source*>(source)->picture;
        for(int32_t row=0;row<h;++row)std::memcpy(p.rgba.data()+size_t(f->rows+row)*p.width*4,from.rgba.data()+(size_t(y+row)*from.width+size_t(x))*4,size_t(w)*4);
    }else {
        Guid id{};
        if(int32_t r=int32_t(comCall(source,4,uint64_t(reinterpret_cast<uintptr_t>(&id))));r<0)return r;
        Out in;
        if(!outFormat(&id,in)){reportOnce("WIC: WriteSource de uma fonte em "+text(&id)+" nao suportado");return UnsupportedPixelFormat;}
        uint32_t stride=uint32_t(w)*bytesOf(in);
        std::vector<uint8_t> buffer(size_t(stride)*uint32_t(h));
        int32_t box[4]={x,y,w,h};
        if(int32_t r=int32_t(comCall(source,7,uint64_t(reinterpret_cast<uintptr_t>(box)),stride,buffer.size(),uint64_t(reinterpret_cast<uintptr_t>(buffer.data()))));r<0)return r;
        for(int32_t row=0;row<h;++row)for(int32_t col=0;col<w;++col)
            toRgba(buffer.data()+size_t(row)*stride+size_t(col)*bytesOf(in),p.rgba.data()+(size_t(f->rows+row)*p.width+size_t(col))*4,in);
    }
    f->rows+=uint32_t(h);
    return Ok;
}
int32_t wic_FrameCommit(void* self) {
    auto f=static_cast<FrameEncode*>(self);
    if(f->committed||!f->sized)return WrongState;
    if(f->rows<f->picture.height)return WrongState;   // not every row written
    auto e=f->encoder;
    Bytes out=e->container==&JpegContainer?encodeJpeg(f->picture,f->quality):e->container==&PngContainer?encodePng(f->picture):encodeBmp(f->picture);
    e->encoded=std::move(out.v);f->committed=true;
    static std::atomic<unsigned> reports{0};
    if(reports++<20)log(std::string("WIC: imagem ")+std::to_string(f->picture.width)+"x"+std::to_string(f->picture.height)+" codificada em "+
                        (e->container==&JpegContainer?"JPEG (qualidade "+std::to_string(int(f->quality*100))+")":e->container==&PngContainer?"PNG":"BMP")+
                        ", "+std::to_string(e->encoded.size())+" bytes");
    return Ok;
}
}
