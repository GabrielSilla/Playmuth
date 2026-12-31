// WIC check (title 0.95): the game's sequence through the Windows x64
// vtables (wic_abi.c) on a PNG the host writes: factory, stream from memory,
// decoder, frame (size, format, pixels), and a converter to BGRA.
#include "../src/gfx/Png.h"
#include "../src/guest_abi.h"
#include "../src/win32/Win32.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "../src/win32/exports.inc"
#undef EXPORT
namespace azimuth::win32 {
void log(const std::string& text){std::printf("log: %s\n",text.c_str());}
void stopGuest(const std::string& reason){std::printf("STOP: %s\n",reason.c_str());std::exit(2);}
}

namespace {
int failures=0;
void check(bool ok,const std::string& what){std::printf("%s %s\n",ok?"ok  ":"FALHOU",what.c_str());if(!ok)++failures;}
uint64_t u(const void* p){return reinterpret_cast<uint64_t>(p);}
uint64_t call(void* object,unsigned slot,uint64_t a=0,uint64_t b=0,uint64_t c=0,uint64_t d=0,uint64_t e=0,uint64_t f=0,uint64_t g=0) {
    auto vtable=*static_cast<void* const* const*>(object);
    return guestCall8(vtable[slot],u(object),a,b,c,d,e,f,g);
}
bool ok(uint64_t hr){return int32_t(uint32_t(hr))>=0;}
const uint8_t Rgba[16]={0x2d,0xad,0xc7,0xf5,0x8d,0x6a,0xdd,0x43,0xa7,0xa8,0xa2,0x99,0x35,0x26,0x1a,0xe9};
const uint8_t Bgra[16]={0x24,0xc3,0xdd,0x6f,0x03,0x4e,0xfe,0x4b,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0f};
}

int main() {
    // 3x2 B,G,R,X pixels: red, green, blue / white, black, grey.
    std::vector<uint32_t> pixels={0x00ff0000,0x0000ff00,0x000000ff,0x00ffffff,0x00000000,0x00808080};
    const char* path="/tmp/azimuth-wic-test.png";
    check(azimuth::gfx::savePng(path,pixels,3,2),"PNG de teste gravado");
    std::ifstream in(path,std::ios::binary);
    std::vector<uint8_t> png((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());

    // The engine's load of a desktop dependency for the game (title 0.95):
    // LoadLibraryExW, then the module "containing" that handle, then GetProcAddress on it.
    const char16_t name[]=u"windowscodecs.dll";
    void* library=win_LoadLibraryExW(reinterpret_cast<const uint16_t*>(name),nullptr,0);
    check(library!=nullptr,"LoadLibraryExW(windowscodecs.dll)");
    void* containing=nullptr;
    check(win_GetModuleHandleExW(4,static_cast<const uint16_t*>(library),&containing)&&containing==library,"GetModuleHandleExW(FROM_ADDRESS) devolve o mesmo modulo");
    check(win_GetProcAddress(containing,"WICCreateImagingFactory_Proxy")!=nullptr,"GetProcAddress(WICCreateImagingFactory_Proxy)");

    void* factory=nullptr;
    check(ok(uint64_t(uint32_t(win_WICCreateImagingFactory_Proxy(0x237,&factory))))&&factory,"WICCreateImagingFactory_Proxy");
    void* stream=nullptr;
    check(ok(call(factory,14,u(&stream)))&&stream,"CreateStream");
    check(ok(call(stream,16,u(png.data()),png.size())),"InitializeFromMemory");
    void* decoder=nullptr;
    check(ok(call(factory,4,u(stream),0,0,u(&decoder)))&&decoder,"CreateDecoderFromStream");
    void* frame=nullptr;
    check(ok(call(decoder,13,0,u(&frame)))&&frame,"GetFrame(0)");
    uint32_t w=0,h=0;
    check(ok(call(frame,3,u(&w),u(&h)))&&w==3&&h==2,"GetSize 3x2 ("+std::to_string(w)+"x"+std::to_string(h)+")");
    uint8_t format[16]={};
    check(ok(call(frame,4,u(format)))&&!std::memcmp(format,Rgba,16),"GetPixelFormat 32bppRGBA");
    uint8_t rgba[24]={};
    check(ok(call(frame,7,0,12,sizeof rgba,u(rgba))),"CopyPixels");
    check(rgba[0]==255&&rgba[1]==0&&rgba[2]==0&&rgba[3]==255&&rgba[4]==0&&rgba[5]==255&&rgba[8+2]==255&&rgba[12+20-12]==128,"pixels RGBA");
    void* converter=nullptr;
    check(ok(call(factory,10,u(&converter)))&&converter,"CreateFormatConverter");
    // Initialize(source, format, dither, palette, alpha (double 0.0), palette type).
    check(ok(call(converter,8,u(frame),u(Bgra),0,0,0,0)),"Initialize para 32bppBGRA");
    uint8_t bgra[24]={};
    check(ok(call(converter,7,0,12,sizeof bgra,u(bgra))),"CopyPixels do conversor");
    check(bgra[0]==0&&bgra[2]==255&&bgra[4]==0&&bgra[5]==255&&bgra[8]==255&&bgra[10]==0,"pixels BGRA");

    // Title 1.59: the engine's encoding of a picture into CreateStreamOnHGlobal's
    // stream (Forza Horizon 3 saving a modified car), decoded back by the host.
    {
        const uint8_t Jpeg[16]={0xaa,0xa5,0xe4,0x19,0x62,0x56,0xc5,0x4f,0xa0,0xc0,0x17,0x58,0x02,0x8e,0x10,0x57};
        const uint8_t Png[16]={0xf4,0xfa,0x7c,0x1b,0x3f,0x71,0x3c,0x47,0xbb,0xcd,0x61,0x37,0x42,0x5f,0xae,0xaf};
        const uint8_t Bmp[16]={0x7e,0xd8,0xf1,0x0a,0xfe,0xfc,0x88,0x41,0xbd,0xeb,0xa7,0x90,0x64,0x71,0xcb,0xe3};
        const uint8_t Bgr24[16]={0x24,0xc3,0xdd,0x6f,0x03,0x4e,0xfe,0x4b,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0c};
        constexpr uint32_t W=67,H=45;   // not multiples of 8: the edge blocks
        std::vector<uint8_t> source(W*H*4);
        for(uint32_t y=0;y<H;++y)for(uint32_t x=0;x<W;++x){auto p=&source[(y*W+x)*4];p[0]=uint8_t(x*3);p[1]=uint8_t(y*5);p[2]=uint8_t(128+x-y);p[3]=255;}   // B,G,R,A
        // Encodes `source` (BGRA) as `container`, through WritePixels or through a bitmap and a converter.
        auto encode=[&](const uint8_t* container,bool throughBitmap,std::vector<uint8_t>& bytes)->bool {
            void* memory=nullptr;
            if(win_CreateStreamOnHGlobal(nullptr,1,&memory)<0||!memory)return false;
            void* encoder=nullptr;void* frame=nullptr;void* options=nullptr;
            bool good=ok(call(factory,8,u(container),0,u(&encoder)))&&encoder&&ok(call(encoder,3,u(memory),2))&&
                      ok(call(encoder,10,u(&frame),u(&options)))&&frame&&options;
            if(good) {
                // IPropertyBag2::Write(1, {ImageQuality}, {VT_R4 0.95}).
                const char16_t key[]=u"ImageQuality";
                uint8_t property[40]={};const char16_t* keyPointer=key;std::memcpy(property+16,&keyPointer,8);
                uint8_t value[24]={};uint16_t type=4;float quality=0.95f;std::memcpy(value,&type,2);std::memcpy(value+8,&quality,4);
                good=ok(call(options,4,1,u(property),u(value)))&&ok(call(frame,3,u(options)))&&ok(call(frame,4,W,H));
            }
            if(good&&!throughBitmap) {
                uint8_t format[16];std::memcpy(format,Bgra,16);
                good=ok(call(frame,6,u(format)))&&!std::memcmp(format,Bgra,16)&&ok(call(frame,10,H,W*4,source.size(),u(source.data())));
            }else if(good) {
                void* bitmap=nullptr;void* converter=nullptr;
                uint8_t format[16];std::memcpy(format,Bgr24,16);
                good=ok(call(factory,20,W,H,u(Bgra),W*4,source.size(),u(source.data()),u(&bitmap)))&&bitmap&&
                     ok(call(factory,10,u(&converter)))&&ok(call(converter,8,u(bitmap),u(Bgr24),0,0,0,0))&&
                     ok(call(frame,6,u(format)))&&ok(call(frame,11,u(converter),0));
                if(converter)call(converter,2);
                if(bitmap)call(bitmap,2);
            }
            good=good&&ok(call(frame,12))&&ok(call(encoder,11));
            // STATSTG's size, then the bytes from the start.
            uint8_t stat[80]={};uint64_t size=0;
            if(good&&ok(call(memory,12,u(stat),1))){std::memcpy(&size,stat+16,8);bytes.resize(size);}
            uint32_t read=0;
            good=good&&size&&ok(call(memory,5,0,0,0))&&ok(call(memory,3,u(bytes.data()),size,u(&read)))&&read==size;
            for(void* o:{options,frame,encoder,memory})if(o)call(o,2);
            return good;
        };
        // Decodes with the host's decoder; the mean difference per channel.
        auto difference=[&](const std::vector<uint8_t>& bytes,double& mean)->bool {
            void* s=nullptr;void* d=nullptr;void* f=nullptr;
            bool good=ok(call(factory,14,u(&s)))&&ok(call(s,16,u(bytes.data()),bytes.size()))&&ok(call(factory,4,u(s),0,0,u(&d)))&&d&&
                      ok(call(d,13,0,u(&f)))&&f;
            uint32_t w=0,h=0;good=good&&ok(call(f,3,u(&w),u(&h)))&&w==W&&h==H;
            std::vector<uint8_t> back(W*H*4);
            good=good&&ok(call(f,7,0,W*4,back.size(),u(back.data())));
            double total=0;
            for(uint32_t n=0;n<W*H;++n)for(int c=0;c<3;++c)total+=std::abs(int(back[n*4+c])-int(source[n*4+(2-c)]));
            mean=total/(W*H*3);
            for(void* o:{f,d,s})if(o)call(o,2);
            return good;
        };
        std::vector<uint8_t> bytes;double mean=0;
        check(encode(Jpeg,false,bytes)&&bytes.size()>200&&bytes[0]==0xff&&bytes[1]==0xd8,"JPEG codificado num stream de CreateStreamOnHGlobal ("+std::to_string(bytes.size())+" bytes)");
        check(difference(bytes,mean)&&mean<4,"JPEG decodificado de volta, diferenca media "+std::to_string(mean));
        bytes.clear();
        check(encode(Jpeg,true,bytes)&&difference(bytes,mean)&&mean<4,"JPEG por CreateBitmapFromMemory, conversor 24bppBGR e WriteSource (diferenca "+std::to_string(mean)+")");
        bytes.clear();
        check(encode(Png,false,bytes)&&difference(bytes,mean)&&mean==0&&bytes.size()<W*H*4/3,
              "PNG comprimido ("+std::to_string(bytes.size())+" bytes de "+std::to_string(W*H*4)+") e decodificado sem perda");
        // A 816x459 picture like the game's (title 1.60: 1.5 MB stored in 1.59): smooth areas and noise.
        {
            constexpr uint32_t BW=816,BH=459;
            std::vector<uint8_t> big(BW*BH*4);uint32_t seed=12345;
            for(uint32_t y=0;y<BH;++y)for(uint32_t x=0;x<BW;++x) {
                seed=seed*1103515245+12345;uint8_t noise=uint8_t((seed>>16)&7);
                auto q=&big[(y*BW+x)*4];q[0]=uint8_t(x/4+noise);q[1]=uint8_t(y/2);q[2]=uint8_t(y<200?200:x%256);q[3]=255;
            }
            void* memory=nullptr;void* encoder=nullptr;void* frame=nullptr;
            win_CreateStreamOnHGlobal(nullptr,1,&memory);
            uint8_t format[16];std::memcpy(format,Bgra,16);
            bool good=ok(call(factory,8,u(Png),0,u(&encoder)))&&ok(call(encoder,3,u(memory),2))&&ok(call(encoder,10,u(&frame),0))&&
                      ok(call(frame,4,BW,BH))&&ok(call(frame,6,u(format)))&&ok(call(frame,10,BH,BW*4,big.size(),u(big.data())))&&
                      ok(call(frame,12))&&ok(call(encoder,11));
            uint8_t stat[80]={};uint64_t size=0;
            if(good&&ok(call(memory,12,u(stat),1)))std::memcpy(&size,stat+16,8);
            // Decoded back, every pixel (windows past 32 KiB, long matches).
            std::vector<uint8_t> png2(size),back(BW*BH*4);uint32_t read=0;
            void* s2=nullptr;void* d2=nullptr;void* f2=nullptr;
            bool same=good&&ok(call(memory,5,0,0,0))&&ok(call(memory,3,u(png2.data()),size,u(&read)))&&ok(call(factory,14,u(&s2)))&&
                      ok(call(s2,16,u(png2.data()),size))&&ok(call(factory,4,u(s2),0,0,u(&d2)))&&ok(call(d2,13,0,u(&f2)))&&
                      ok(call(f2,7,0,BW*4,back.size(),u(back.data())));
            for(uint32_t n=0;same&&n<BW*BH;++n)same=back[n*4]==big[n*4+2]&&back[n*4+1]==big[n*4+1]&&back[n*4+2]==big[n*4];
            for(void* o:{f2,d2,s2})if(o)call(o,2);
            check(same,"PNG 816x459 decodificado de volta sem perda");
            check(good&&size&&size<big.size()/3,"PNG 816x459 comprimido: "+std::to_string(size)+" bytes (sem compressao seriam ~"+std::to_string(big.size())+")");
            for(void* o:{frame,encoder,memory})if(o)call(o,2);
        }
        bytes.clear();
        check(encode(Bmp,false,bytes)&&difference(bytes,mean)&&mean==0,"BMP codificado e decodificado sem perda");
        // The launcher's copy of a game's picture (data\titles\<title>\art\splash.jpg):
        // a JPEG encoded into IWICStream::InitializeFromFilename's file, read back by name.
        {
            char temp[]="/tmp/azimuth-wic-files-XXXXXX";
            if(!mkdtemp(temp))return 1;
            const std::string dir=temp;
            std::filesystem::create_directories(dir+"/art");
            azimuth::win32::configure({0,0,u"E:\\azimuth.exe","azimuth.exe",{{u"E:",dir}},u"E:\\",{}});
            const char16_t file[]=u"E:\\art\\splash.jpg";
            void* out=nullptr;void* encoder=nullptr;void* frame=nullptr;
            uint8_t format[16];std::memcpy(format,Bgra,16);
            bool good=ok(call(factory,14,u(&out)))&&out&&ok(call(out,15,u(file),0x40000000))&&
                      ok(call(factory,8,u(Jpeg),0,u(&encoder)))&&ok(call(encoder,3,u(out),2))&&ok(call(encoder,10,u(&frame),0))&&
                      ok(call(frame,4,W,H))&&ok(call(frame,6,u(format)))&&ok(call(frame,10,H,W*4,source.size(),u(source.data())))&&
                      ok(call(frame,12))&&ok(call(encoder,11));
            for(void* o:{frame,encoder,out})if(o)call(o,2);
            std::ifstream written(dir+"/art/splash.jpg",std::ios::binary);
            std::vector<uint8_t> jpeg((std::istreambuf_iterator<char>(written)),std::istreambuf_iterator<char>());
            check(good&&jpeg.size()>200&&jpeg[0]==0xff&&jpeg[1]==0xd8,"InitializeFromFilename: JPEG gravado em E:\\art\\splash.jpg ("+std::to_string(jpeg.size())+" bytes)");
            check(difference(jpeg,mean)&&mean<4,"InitializeFromFilename: o arquivo decodifica de volta (diferenca "+std::to_string(mean)+")");
            void* in=nullptr;std::vector<uint8_t> first(4);uint32_t read=0;
            check(ok(call(factory,14,u(&in)))&&ok(call(in,15,u(file),0x80000000))&&ok(call(in,3,u(first.data()),4,u(&read)))&&read==4&&first[0]==0xff&&first[1]==0xd8,
                  "InitializeFromFilename para leitura");
            if(in)call(in,2);
            void* missing=nullptr;const char16_t none[]=u"E:\\none\\tile.png";
            check(ok(call(factory,14,u(&missing)))&&uint32_t(call(missing,15,u(none),0x40000000))==0x80070003,"InitializeFromFilename numa pasta que nao existe: ERROR_PATH_NOT_FOUND");
            if(missing)call(missing,2);
            std::filesystem::remove_all(dir);
        }
    }
    for(void* o:{converter,frame,decoder,stream,factory})call(o,2);
    std::printf(failures?"FALHOU: %d verificacoes de WIC\n":"OK: WIC (fabrica, stream, decodificador, quadro e conversor)\n",failures);
    return failures?1:0;
}
