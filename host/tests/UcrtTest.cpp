// The Universal CRT and the rest of Forza Horizon 3's desktop imports (title
// 1.55): the functions called the way msvcp140, concrt140 and the game call
// them, with Windows' argument layouts (a va_list is an array of 8-byte slots).
#include "../src/Teb.h"
#include "../src/win32/Win32.h"
#include "../src/HostHeap.h"
#include "../src/gpu/Radv.h"
#include "../src/gpu/VulkanAbi.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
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
const uint16_t* w(const char16_t* s){return reinterpret_cast<const uint16_t*>(s);}
std::u16string text(const uint16_t* s){return std::u16string(reinterpret_cast<const char16_t*>(s));}
uint64_t slot(const void* p){return reinterpret_cast<uint64_t>(p);}
uint64_t slot(double d){uint64_t v;std::memcpy(&v,&d,8);return v;}
// _PIFV initializers, as the CRT's tables hold them.
int calls=0;
__attribute__((ms_abi)) int initOk(){++calls;return 0;}
__attribute__((ms_abi)) int initFails(){++calls;return 7;}
}

int main() {
    azimuth::ProcessBlock processBlock(0);
    azimuth::ThreadBlock thread(processBlock,nullptr,nullptr,256);
    if(thread.enter()){std::fprintf(stderr,"gs nao configurado\n");return 1;}

    {
        auto sha256=reinterpret_cast<void*>(0x41);
        uint8_t input[]={'a','b','c'},digest[32]={};
        constexpr uint8_t expected[]={
            0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
            0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
        check(!win_BCryptHash(sha256,nullptr,0,input,3,digest,32)&&!std::memcmp(digest,expected,32),
              "BCryptHash com pseudo-handle SHA-256");
        check(win_BCryptHash(sha256,nullptr,0,input,3,digest,31)<0&&
              win_BCryptCloseAlgorithmProvider(sha256,0)<0,"BCrypt rejeita tamanho incorreto e fechamento de pseudo-handle");
    }
    {
        uint16_t wide[3]={0,0,123};
        const char* input="A\xff";
        check(win_mbrtowc(wide,input,0,nullptr)==uint64_t(-2)&&!wide[0],"mbrtowc sem bytes");
        check(win_mbrtowc(wide,input,1,nullptr)==1&&wide[0]=='A'&&win_mbrlen("",1,nullptr)==0,"mbrtowc no locale C");
        check(win_mbsrtowcs(nullptr,&input,0,nullptr)==2&&*input=='A',"mbsrtowcs mede sem consumir");
        check(win_mbsrtowcs(wide,&input,1,nullptr)==1&&*input=='\xff',"mbsrtowcs parcial");
        check(win_mbsrtowcs(wide,&input,2,nullptr)==1&&!input&&wide[0]==255&&!wide[1]&&wide[2]==123,"mbsrtowcs retoma e termina");
        char byte=0;
        uint64_t written=UINT64_MAX;
        check(!win_wcrtomb_s(&written,&byte,1,255,nullptr)&&written==1&&uint8_t(byte)==255,"wcrtomb_s no locale C");
        check(win_wcrtomb_s(&written,&byte,1,256,nullptr)==42&&written==UINT64_MAX,"wcrtomb_s erro de 64 bits");
        check(win_wcrtomb(&byte,256,nullptr)==UINT64_MAX&&*win__errno()==42,"wcrtomb EILSEQ");
    }
    {
        auto heap=win_HeapCreate(1,0,4096);
        auto other=win_HeapCreate(0,0,0);
        check(heap&&other&&heap!=other,"heaps privados distintos");
        auto data=static_cast<uint8_t*>(win_HeapAlloc(heap,8,2048));
        check(data&&data[0]==0&&win_HeapSize(heap,0,data)==2048,"HeapAlloc privado zerado");
        if(data) {
            data[0]=73;
            check(!win_HeapFree(other,0,data)&&!win_HeapValidate(other,0,data),"rejeita bloco de outro heap");
            check(!win_HeapReAlloc(heap,0,data,4097)&&data[0]==73,"limite preserva bloco anterior");
            auto grown=static_cast<uint8_t*>(win_HeapReAlloc(heap,8,data,4096));
            check(grown&&grown[0]==73&&!grown[4095],"HeapReAlloc privado preserva e zera");
            check(grown&&win_HeapFree(heap,0,grown)&&!win_HeapFree(heap,0,grown),"rejeita segunda liberacao");
        }
        check(win_HeapAlloc(heap,0,4096)&&win_HeapDestroy(heap)&&!win_HeapAlloc(heap,0,1),"HeapDestroy invalida heap com blocos");
        check(win_HeapDestroy(other)&&!win_HeapDestroy(win_GetProcessHeap()),"protege heap do processo");
        char date[16]{};
        int64_t epoch=0;
        check(win__strftime_l(date,sizeof date,"%Y-%m-%d",win__localtime64(&epoch),nullptr)==10&&
              !std::strcmp(date,"1970-01-01"),"formato de data do CRT");
    }
    // Language and speech labels requested by Azimuth 1.0.4.
    {
        uint16_t label[128]={};
        auto matches=[&](const char16_t* tag,uint32_t type,const char16_t* expected) {
            int needed=win_GetLocaleInfoEx(w(tag),type,nullptr,0);
            return needed==int(std::u16string(expected).size()+1)&&
                   win_GetLocaleInfoEx(w(tag),type,label,needed)==needed&&text(label)==expected;
        };
        check(matches(u"de",0x1001,u"German")&&matches(u"es-MX",0x1002,u"Mexico")&&
              matches(u"es-ES",0x1002,u"Spain"),"nomes de idiomas e regioes");
        check(matches(u"en",0x1001,u"English")&&!win_GetLocaleInfoEx(w(u"en"),0x1002,label,128)&&
              !win_GetLocaleInfoEx(w(u"zh-Hant"),0x1002,nullptr,0)&&matches(u"en-GB",0x1002,u"United Kingdom"),
              "idiomas sem regiao nao recebem parenteses vazios");
        check(matches(u"pt-BR",0x72,u"Portuguese (Brazil)")&&matches(u"PT_pt",0x72,u"Portuguese (Portugal)")&&
              matches(u"zh-Hans",0x72,u"Chinese (Simplified)")&&matches(u"zh-Hant",0x72,u"Chinese (Traditional)"),
              "variantes regionais e escritas");
        check(matches(nullptr,0x72,u"English (United States)")&&matches(u"xx-YY",0x72,u"xx-YY")&&
              matches(u"fr",0x80001001,u"French"),"idioma padrao, identificador desconhecido e sinalizadores");
        check(!win_GetLocaleInfoEx(w(u"ja"),0x1001,label,2)&&win_GetLastError()==122,
              "GetLocaleInfoEx recusa buffer insuficiente");
    }

    // _initterm_e: stops at the first initializer that fails, with its result.
    void* table[]={reinterpret_cast<void*>(&initOk),nullptr,reinterpret_cast<void*>(&initFails),reinterpret_cast<void*>(&initOk)};
    check(win__initterm_e(table,table+4)==7&&calls==2,"_initterm_e para no primeiro inicializador que falha");
    calls=0;
    check(win__initterm_e(table,table+2)==0&&calls==1,"_initterm_e sem falhas devolve 0");

    // Legacy MSVCRT calls used by the FH2 weather plugin.
    {
        uint16_t wide[8]={1,1,1,1,1};
        check(win_wcsncpy(wide,w(u"abc"),5)==wide&&wide[4]==0&&win_wcscmp(wide,w(u"abc"))==0&&
              win_wcschr(wide,'b')==wide+1&&win_wcschr(wide,0)==wide+3,"wcsncpy, wcscmp e wcschr");
        uint64_t args[]={slot(u"fog"),7};
        check(win__vsnwprintf(wide,8,w(u"%s %d"),args)==5&&text(wide)==u"fog 7","_vsnwprintf com %s largo");
        char bytes[4]={0,0,0,'!'};
        check(win__vsnprintf(bytes,3,"%04d",args+1)==-1&&!std::memcmp(bytes,"000!",4),"_vsnprintf truncado sem NUL");
    }
    // Secure strings.
    char small[6];
    check(win_strcpy_s(small,sizeof small,"abcde")==0&&!std::strcmp(small,"abcde"),"strcpy_s cabe");
    check(win_strcpy_s(small,sizeof small,"abcdef")==34&&small[0]==0,"strcpy_s nao cabe: ERANGE e buffer vazio");
    check(win_strncpy_s(small,sizeof small,"abcdefgh",~0ull)==80&&!std::strcmp(small,"abcde"),"strncpy_s com _TRUNCATE corta");
    win_strcpy_s(small,sizeof small,"ab");
    check(win_strcat_s(small,sizeof small,"cd")==0&&!std::strcmp(small,"abcd"),"strcat_s");
    uint16_t wide[8];
    check(win_wcscpy_s(wide,8,w(u"hello"))==0&&text(wide)==u"hello","wcscpy_s");
    check(win_wcsncpy_s(wide,8,w(u"abcdef"),3)==0&&text(wide)==u"abc","wcsncpy_s com contagem");
    check(win_wcsnlen(w(u"abcdef"),4)==4&&win_strnlen("ab",9)==2,"wcsnlen e strnlen");
    check(win__stricmp("Hello","hELLO")==0&&win__strnicmp("abcX","ABCy",3)==0&&win__wcsicmp(w(u"Ab"),w(u"aB"))==0,"comparacoes sem caixa");
    check(win_wcsncmp(w(u"abc"),w(u"abd"),2)==0&&win_wcsncmp(w(u"abc"),w(u"abd"),3)<0,"wcsncmp");
    uint16_t tokens[]={'a',',','b',',',',','c',0};uint16_t* context=nullptr;
    auto t1=win_wcstok_s(tokens,w(u","),&context);auto t2=win_wcstok_s(nullptr,w(u","),&context);
    auto t3=win_wcstok_s(nullptr,w(u","),&context);auto t4=win_wcstok_s(nullptr,w(u","),&context);
    check(t1&&text(t1)==u"a"&&t2&&text(t2)==u"b"&&t3&&text(t3)==u"c"&&!t4,"wcstok_s");
    char narrowText[16];uint64_t converted=0;
    check(win_wcstombs_s(&converted,narrowText,sizeof narrowText,w(u"abc"),~0ull)==0&&converted==4&&!std::strcmp(narrowText,"abc"),"wcstombs_s");

    // Numbers.
    char number[40];
    check(win__itoa_s(-42,number,sizeof number,10)==0&&!std::strcmp(number,"-42"),"_itoa_s base 10 com sinal");
    check(win__itoa_s(-1,number,sizeof number,16)==0&&!std::strcmp(number,"ffffffff"),"_itoa_s base 16 sem sinal");
    check(win__i64toa_s(INT64_MIN,number,sizeof number,10)==0&&!std::strcmp(number,"-9223372036854775808"),"_i64toa_s minimo");
    check(win__ui64toa_s(255,number,3,10)==34,"_ui64toa_s sem espaco: ERANGE");
    uint16_t wideNumber[24];
    check(win__ui64tow_s(0xabcULL,wideNumber,24,16)==0&&text(wideNumber)==u"abc","_ui64tow_s");
    uint16_t* end=nullptr;const uint16_t* source=w(u"  -123xyz");
    check(win_wcstol(source,&end,10)==-123&&end==source+6,"wcstol com ponteiro de fim");
    check(std::fabs(win_wcstod(w(u"2.5e1"),nullptr)-25.0)<1e-12&&std::fabs(win_wcstof(w(u"0.5"),nullptr)-0.5f)<1e-6,"wcstod e wcstof");
    check(win__wcstoui64(w(u"ffffffffffffffff"),nullptr,16)==~0ull&&win_atoi("77")==77&&win__atoi64("-5000000000")==-5000000000LL,"_wcstoui64, atoi e _atoi64");
    uint64_t division=win_ldiv(-7,2);
    check(int32_t(uint32_t(division))==-3&&int32_t(uint32_t(division>>32))==-1,"ldiv no formato ldiv_t");

    // Paths.
    char drive[4],dir[64],name[32],ext[16];
    win__splitpath("C:\\games\\fh3\\Forza.exe",drive,dir,name,ext);
    check(!std::strcmp(drive,"C:")&&!std::strcmp(dir,"\\games\\fh3\\")&&!std::strcmp(name,"Forza")&&!std::strcmp(ext,".exe"),"_splitpath");
    char made[64];
    check(win__makepath_s(made,sizeof made,"D","\\saves","slot1","sav")==0&&!std::strcmp(made,"D:\\saves\\slot1.sav"),"_makepath_s");

    // Math and classification.
    check(win__dclass(INFINITY)==1&&win__dclass(NAN)==2&&win__dclass(1.0)==-1&&win__dclass(0.0)==0&&win__fdclass(1e-40f)==-2,"_dclass e _fdclass (valores do Windows)");
    check(win__dsign(-0.0)!=0&&win__fdsign(1.0f)==0&&win__isnan(NAN)&&!win__finite(INFINITY),"_dsign, _isnan, _finite");
    check(std::fabs(win_powf(2.0f,10.0f)-1024.0f)<1e-3&&std::fabs(win_atan2f(1.0f,1.0f)-0.7853982f)<1e-6,"powf e atan2f");

    // Character classes of the "C" locale.
    auto table16=win___pctype_func();
    check((table16['A']&0x101)==0x101&&(table16['z']&0x102)==0x102&&(table16[' ']&0x48)==0x48&&table16[-1]==0,"__pctype_func");
    check(win_isupper('Q')&&!win_isupper('q')&&win_isdigit('7')&&win_toupper('b')=='B'&&win_iswspace(0x3000),"isupper, isdigit, toupper, iswspace");

    // printf family.
    char out[32];
    uint64_t args1[]={slot("abc"),42};
    check(win___stdio_common_vsprintf_s(0,out,sizeof out,"%s=%d",nullptr,args1)==6&&!std::strcmp(out,"abc=42"),"__stdio_common_vsprintf_s");
    check(win___stdio_common_vsprintf_s(0,out,4,"%s=%d",nullptr,args1)==-1&&out[0]==0,"__stdio_common_vsprintf_s sem espaco");
    check(win___stdio_common_vsnprintf_s(0,out,sizeof out,3,"%s=%d",nullptr,args1)==-1&&!std::strcmp(out,"abc"),"__stdio_common_vsnprintf_s corta em maxCount");
    check(win___stdio_common_vsnprintf_s(0,out,5,~0ull,"%s=%d",nullptr,args1)==-1&&!std::strcmp(out,"abc="),"__stdio_common_vsnprintf_s com _TRUNCATE");
    uint16_t wout[32];
    uint64_t args2[]={slot(u"wide"),slot("narrow"),slot(1.5)};
    // Legacy (Visual C++'s default): %s is wide in a wide printf, %S narrow.
    check(win___stdio_common_vswprintf(4,wout,32,w(u"%s|%S|%.1f"),nullptr,args2)==15&&text(wout)==u"wide|narrow|1.5","__stdio_common_vswprintf (especificadores largos legados)");
    uint64_t args3[]={slot("narrow"),slot(u"wide")};
    check(win___stdio_common_vswprintf_s(0,wout,32,w(u"%s %ls"),nullptr,args3)==11&&text(wout)==u"narrow wide","__stdio_common_vswprintf_s (ISO: %s estreito)");
    check(win___stdio_common_vswprintf(4,nullptr,0,w(u"%s"),nullptr,args2)==4,"__stdio_common_vswprintf sem buffer devolve o tamanho");
    check(win___stdio_common_vsnwprintf_s(4,wout,32,2,w(u"%s"),nullptr,args2)==-1&&text(wout)==u"wi","__stdio_common_vsnwprintf_s");
    // swscanf: a number and a wide word.
    int32_t value=0;uint16_t word[16]={};
    uint64_t args4[]={slot(&value),slot(word)};
    check(win___stdio_common_vswscanf(4,w(u"12 carro"),~0ull,w(u"%d %s"),nullptr,args4)==2&&value==12&&text(word)==u"carro","__stdio_common_vswscanf");

    // Time names.
    auto days=win__Getdays();
    check(days&&!std::strncmp(days,":Sun:Sunday:Mon:Monday",22),"_Getdays");
    win_free(days);
    auto names=static_cast<char**>(win__Gettnames());
    auto wideNames=reinterpret_cast<uint16_t**>(reinterpret_cast<uint8_t*>(names)+43*8+8);
    check(names&&!std::strcmp(names[0],"Sun")&&!std::strcmp(names[13],"Saturday")&&!std::strcmp(names[42],"HH:mm:ss")&&
          text(wideNames[39])==u"PM"&&text(wideNames[43]).empty(),"_Gettnames (__crt_lc_time_data)");
    win_free(names);

    // Windows Runtime strings.
    void* a=nullptr;void* b=nullptr;void* joined=nullptr;void* copy=nullptr;
    check(win_WindowsCreateString(w(u"Forza"),5,&a)==0&&win_WindowsGetStringLen(a)==5,"WindowsCreateString");
    uint8_t header[24];
    check(win_WindowsCreateStringReference(w(u"Horizon"),7,header,&b)==0,"WindowsCreateStringReference");
    check(win_WindowsConcatString(a,b,&joined)==0&&text(win_WindowsGetStringRawBuffer(joined,nullptr))==u"ForzaHorizon","WindowsConcatString");
    int32_t order=9;
    check(win_WindowsCompareStringOrdinal(a,b,&order)==0&&order<0,"WindowsCompareStringOrdinal");
    check(win_WindowsDuplicateString(b,&copy)==0&&copy!=b&&win_WindowsGetStringLen(copy)==7,"WindowsDuplicateString copia a referencia");
    uint32_t emptySize=9;
    check(text(win_WindowsGetStringRawBuffer(nullptr,&emptySize)).empty()&&emptySize==0,"HSTRING nulo e a string vazia");
    win_WindowsDeleteString(a);win_WindowsDeleteString(b);win_WindowsDeleteString(joined);win_WindowsDeleteString(copy);

    // Winsock: address text works, sockets do not exist.
    uint8_t v4[4],v6[16];char address[64];
    check(win_inet_pton(2,"192.168.15.12",v4)==1&&v4[0]==192&&v4[3]==12,"inet_pton IPv4");
    check(win_inet_pton(2,"300.1.1.1",v4)==0,"inet_pton recusa octeto invalido");
    check(win_inet_pton(23,"fe80::1:2",v6)==1&&v6[0]==0xfe&&v6[1]==0x80&&v6[13]==1&&v6[15]==2,"inet_pton IPv6");
    check(win_inet_ntop(23,v6,address,sizeof address)&&!std::strcmp(address,"fe80::1:2"),"inet_ntop IPv6");
    check(win_inet_ntop(2,v4,address,sizeof address)&&!std::strcmp(address,"192.168.15.12"),"inet_ntop IPv4");
    check(win_socket(2,1,6)==~0ull&&win_WSAGetLastError()==10050,"socket falha com WSAENETDOWN");
    void* list=reinterpret_cast<void*>(1);
    check(win_getaddrinfo("example.com",nullptr,nullptr,&list)==11001&&!list,"getaddrinfo nao resolve");

    // Libraries the game loads by name and Winsock by ordinal.
    auto ucrt=win_LoadLibraryExW(w(u"ucrtbase.dll"),nullptr,0);
    check(ucrt&&win_GetProcAddress(ucrt,"_initterm_e"),"ucrtbase.dll servido pelo msvcrt do host");
    auto crt=win_LoadLibraryA("msvcrt.dll");
    using Delete=void (__attribute__((ms_abi)) *)(void*);
    auto scalarDelete=reinterpret_cast<Delete>(win_GetProcAddress(crt,"??3@YAXPEAX@Z"));
    check(crt&&scalarDelete,"msvcrt.dll exporta operator delete para XG");
    if(scalarDelete) {
        scalarDelete(win_malloc(128));
        scalarDelete(nullptr);
    }
    auto winsock=win_LoadLibraryExW(w(u"WS2_32.dll"),nullptr,0);
    check(winsock&&win_GetProcAddress(winsock,reinterpret_cast<const char*>(uintptr_t(23)))==win_GetProcAddress(winsock,"socket"),"ws2_32 #23 e socket");
    auto combase=win_LoadLibraryExW(w(u"combase.dll"),nullptr,0);
    check(combase&&win_GetProcAddress(combase,"CoTaskMemAlloc")&&win_GetProcAddress(combase,"WindowsCreateStringReference"),"combase com as funcoes COM do ole32");

    // Title 1.56: the engine's file wrapper and the game's DLLs.
    check(win___doserrno()!=nullptr&&win__wtoi64(w(u"-9000000000"))==-9000000000LL&&win_wcstoull(w(u"0x10"),nullptr,16)==16,"__doserrno, _wtoi64, wcstoull");
    void* missingFile=reinterpret_cast<void*>(1);
    check(win__wfopen_s(&missingFile,w(u"Z:\\nao\\existe.bin"),w(u"rb"))!=0&&!missingFile,"_wfopen_s de arquivo inexistente falha sem FILE");
    uint8_t guid[16]={0x78,0x56,0x34,0x12,0xbc,0x9a,0xf0,0xde,1,2,3,4,5,6,7,8};uint16_t guidText[40];
    check(win_StringFromGUID2(guid,guidText,40)==39&&text(guidText)==u"{12345678-9ABC-DEF0-0102-030405060708}","StringFromGUID2");
    void* empty=nullptr;int32_t embedded=9;
    check(win_WindowsIsStringEmpty(nullptr)&&win_WindowsCreateString(w(u"a\0b"),3,&empty)==0&&!win_WindowsIsStringEmpty(empty)&&
          win_WindowsStringHasEmbeddedNull(empty,&embedded)==0&&embedded==1,"WindowsIsStringEmpty e WindowsStringHasEmbeddedNull");
    win_WindowsDeleteString(empty);
    check(win_RoOriginateErrorW(int32_t(0x80004005),0,w(u"teste"))==0,"RoOriginateErrorW registra e devolve FALSE");
    check(combase&&win_GetProcAddress(combase,"StringFromGUID2")&&ucrt&&win_GetProcAddress(ucrt,"__doserrno")&&win_GetProcAddress(ucrt,"_wfopen_s"),"combase!StringFromGUID2, ucrtbase!__doserrno e _wfopen_s");

    // Title 1.57: the memory report's counters.
    {
        auto before=azimuth::heapStats();
        void* small=azimuth::heapAlloc(1000,16,false);
        auto allocated=azimuth::heapStats();
        azimuth::heapFree(small);
        auto freed=azimuth::heapStats();
        check(allocated.arenaLive>before.arenaLive&&allocated.arenaRequested==before.arenaRequested+1000&&
              freed.arenaLive==before.arenaLive&&freed.arenaRequested==before.arenaRequested&&freed.arenaQuarantine>allocated.arenaQuarantine,
              "heapStats: bloco pequeno vivo, depois em quarentena");
        void* large=azimuth::heapAlloc(4u<<20,16,false);
        auto withLarge=azimuth::heapStats();
        azimuth::heapFree(large);
        auto withoutLarge=azimuth::heapStats();
        check(withLarge.largeCount==before.largeCount+1&&withLarge.largeBytes>=before.largeBytes+(4u<<20)&&
              withoutLarge.largeCount==before.largeCount&&withoutLarge.largeBytes==before.largeBytes,"heapStats: bloco grande contado e descontado");
        (void)azimuth::gpu::vulkanMemoryStats();
        hostVulkanMemoryAllocated(0x1000,64u<<20,3);hostVulkanMemoryAllocated(0x2000,16u<<20,1);
        hostVulkanMemoryFreed(0x1000);hostVulkanMemoryFreed(0x9999);
        auto device=azimuth::gpu::vulkanMemoryStats();
        check(device.liveBytes==(16u<<20)&&device.liveCount==1&&device.peakBytes>=(80u<<20)&&device.typeBytes[3]==0&&device.typeBytes[1]==(16u<<20)&&
              device.allocatedSince==(80u<<20)&&device.freedSince==(64u<<20)&&device.largestLive==(16u<<20),"memoria Vulkan viva, pico e por tipo");
        hostVulkanMemoryFreed(0x2000);
        VulkanRecovery recovery{};
        hostVulkanReleaseCache(8192,&recovery);
        hostVulkanReportRecovery(&recovery,8192,0,-2);
        recovery.released=8192;
        hostVulkanReportRecovery(&recovery,8192,0,0);
        hostVulkanReportRecovery(&recovery,8192,0,-2);
        auto totals=azimuth::gpu::vulkanMemoryStats();
        check(totals.outOfMemory==3&&totals.retries==2&&totals.recovered==1&&totals.releasedBytes==16384,
              "Vulkan: contagem de falhas, novas tentativas e recuperacoes");
    }
    {
        constexpr size_t bytes=128u<<10;
        auto before=azimuth::heapStats();
        auto block=static_cast<uint8_t*>(azimuth::heapAlloc(bytes,64,false));
        auto allocated=azimuth::heapStats();
        check(block&&uintptr_t(block)%64==0&&azimuth::heapUsable(block)==bytes&&
              allocated.arenaLive-before.arenaLive<=bytes+128,"cache de leitura: bloco compacto de 128 KiB alinhado");
        azimuth::heapFree(block);
        auto after=azimuth::heapStats();
        check(after.arenaLive==before.arenaLive,"cache de leitura: devolucao do bloco compacto");
    }
    // Title 1.58: free blocks of 64 KiB or more give their pages back once out
    // of the quarantine, and are committed again when reused.
    {
        constexpr size_t Big=100u<<10;
        std::vector<void*> big(50),small(4200);
        for(auto& b:big){b=azimuth::heapAlloc(Big,16,false);std::memset(b,0xab,Big);}
        auto before=azimuth::heapStats();
        for(auto b:big)azimuth::heapFree(b);
        for(auto& b:small)b=azimuth::heapAlloc(32,16,false);
        for(auto b:small)azimuth::heapFree(b);   // pushes the big ones out of the quarantine
        auto released=azimuth::heapStats();
        check(released.releasedBlocks>=before.releasedBlocks+50&&released.arenaReleased>=before.arenaReleased+50*(64u<<10),
              "blocos livres de 100 KiB devolvem suas paginas");
        bool intact=true;
        for(auto& b:big) {
            b=azimuth::heapAlloc(Big,4096,false);
            std::memset(b,0x5a,Big);
            intact=intact&&uintptr_t(b)%4096==0&&static_cast<uint8_t*>(b)[Big-1]==0x5a&&azimuth::heapUsable(b)==Big;
        }
        auto reused=azimuth::heapStats();
        check(intact&&reused.recommits>=released.recommits+50&&reused.arenaReleased<released.arenaReleased,"blocos devolvidos voltam a ser usados com recommit");
        for(auto b:big)azimuth::heapFree(b);
        auto returned=azimuth::heapStats();
        check(returned.corruptions==reused.corruptions&&returned.arenaLive==released.arenaLive,
              "blocos reutilizados com alinhamento maior voltam para a quarentena");
        azimuth::heapFree(big[0]);   // freed twice: refused, not listed again
        check(azimuth::heapStats().corruptions==reused.corruptions+1,"bloco liberado duas vezes recusado");
    }
    // Eight threads allocating and freeing sizes from 16 bytes to 900 KiB,
    // each block checked before it is freed (shards, stealing, release).
    {
        std::atomic<int> bad{0};
        auto corruptionsBefore=azimuth::heapStats().corruptions;
        std::vector<std::thread> threads;
        for(int t=0;t<8;++t)threads.emplace_back([t,&bad]{
            uint32_t seed=0x9e3779b9u*(t+1);
            auto next=[&]{seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;};
            struct Live {uint8_t* p;size_t n;uint8_t v;};
            std::vector<Live> live;
            for(int i=0;i<30000;++i) {
                if(live.size()<64&&(next()&1)) {
                    size_t n=(next()&3)==0?(16+next()%(900u<<10)):(16+next()%4096);
                    auto p=static_cast<uint8_t*>(azimuth::heapAlloc(n,16,false));
                    if(!p){bad++;continue;}
                    uint8_t v=uint8_t(next());p[0]=v;p[n-1]=v;p[n/2]=v;live.push_back({p,n,v});
                }else if(!live.empty()) {
                    auto k=next()%live.size();auto e=live[k];
                    if(e.p[0]!=e.v||e.p[e.n-1]!=e.v||e.p[e.n/2]!=e.v)bad++;
                    azimuth::heapFree(e.p);live[k]=live.back();live.pop_back();
                }
            }
            for(auto& e:live)azimuth::heapFree(e.p);
        });
        for(auto& t:threads)t.join();
        auto after=azimuth::heapStats();
        check(bad==0&&after.corruptions==corruptionsBefore,"8 threads com blocos de 16 B a 900 KiB sem corrupcao");
        std::printf("     (devolvidos %zu blocos, %zu recommits, %zu blocos e %zu espacos de outros shards, arenas %zu MiB)\n",
                    after.releasedBlocks,after.recommits,after.stolenBlocks,after.stolenSpace,after.arenaChunks>>20);
    }

    std::printf("%s: %d falha(s)\n",failures?"FALHOU":"ok",failures);
    return failures?1:0;
}
