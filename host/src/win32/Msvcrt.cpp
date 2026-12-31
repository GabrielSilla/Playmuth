// msvcrt.dll for the DLLs the host loads (vkd3d-proton is built by mingw-w64
// against it). Where the Windows C library differs from the host's, the
// Windows form is kept: long is 32 bits, wchar_t 16, a FILE* is an opaque
// handle (the host's FILE, or one of __iob_func's three), va_list points to
// 8-byte slots. stdout and stderr become lines of the host's log.
#include "Win32.h"
#include "WriteWatch.h"
#include "WatchedIo.h"
#include "RepeatedAudioLog.h"
#include "../guest_abi.h"
#include "../HostHeap.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "exports.inc"
#undef EXPORT

using namespace azimuth::win32;

namespace {
// ---- FILE ----------------------------------------------------------------
// __iob_func's three FILE structures (msvcrt's 48-byte _iobuf): only their
// addresses matter. Every other FILE* is the host's own.
uint8_t standardFiles[3][48];
struct Stream {std::mutex lock;std::string pending;const char* name;};
Stream outStream{{},{},"stdout"},errStream{{},{},"stderr"};
RepeatedAudioLog repeatedAudio;
Stream* logStream(void* file) {
    if(file==standardFiles[1])return &outStream;
    if(file==standardFiles[2])return &errStream;
    return nullptr;
}
// Text written to stdout or stderr: whole lines go to the log.
void toLog(Stream& s,const char* data,size_t size) {
    std::lock_guard<std::mutex> lock(s.lock);
    s.pending.append(data,size);
    size_t end;
    while((end=s.pending.find('\n'))!=std::string::npos) {
        auto line=s.pending.substr(0,end);
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        if(&s!=&errStream||repeatedAudio.accept(line))log(std::string("[")+s.name+"] "+line);
        s.pending.erase(0,end+1);
    }
}
FILE* hostFile(void* file) {
    if(file==standardFiles[0])return stdin;
    return static_cast<FILE*>(file);
}
// A Windows path the DLL names, served by the host's mounts; empty if outside them.
std::string pathFor(const std::u16string& windowsPath) {
    return hostPath(fullPath(windowsPath));
}
std::string mode(const char* windowsMode) {
    std::string m;for(auto c=windowsMode;*c;++c)if(*c!='t'&&*c!='N'&&*c!='D'&&*c!='T'&&*c!='S'&&*c!='R')m+=*c;
    return m;
}

// ---- printf with a Windows va_list -----------------------------------------
// Each conversion is handed to the host's snprintf with its own argument,
// read from the next 8-byte slot with the Windows sizes.
std::string format(const char* text,const uint64_t* args) {
    std::string out;
    auto next=[&]{return *args++;};
    for(auto p=text;*p;) {
        if(*p!='%'){out+=*p++;continue;}
        auto start=p++;
        if(*p=='%'){out+='%';++p;continue;}
        std::string spec="%";
        while(*p&&std::strchr("-+ #0'",*p))spec+=*p++;
        if(*p=='*'){spec+=std::to_string(int32_t(next()));++p;}else while(std::isdigit(uint8_t(*p)))spec+=*p++;
        if(*p=='.') {
            spec+=*p++;
            if(*p=='*'){spec+=std::to_string(int32_t(next()));++p;}else while(std::isdigit(uint8_t(*p)))spec+=*p++;
        }
        // Length: 64-bit for ll, I64, j, z, t, I (size_t) and L on integers;
        // long (l) is 32 bits on Windows; l/w on c and s means wide.
        int bits=32;bool wide=false;
        for(;;) {
            if(p[0]=='I'&&p[1]=='6'&&p[2]=='4'){bits=64;p+=3;}
            else if(p[0]=='I'&&p[1]=='3'&&p[2]=='2'){bits=32;p+=3;}
            else if(*p=='I'||*p=='j'||*p=='z'||*p=='t'){bits=64;++p;}
            else if(p[0]=='l'&&p[1]=='l'){bits=64;p+=2;}
            else if(*p=='l'||*p=='w'){wide=true;++p;}
            else if(p[0]=='h'&&p[1]=='h'){bits=8;p+=2;}
            else if(*p=='h'){bits=16;++p;}
            else if(*p=='L'){bits=64;++p;}
            else break;
        }
        char conversion=*p;if(!conversion){out.append(start);break;}
        ++p;
        char buffer[512];
        switch(conversion) {
            case 'd':case 'i': {
                uint64_t raw=next();
                long long value=bits==64?(long long)raw:bits==16?(long long)int16_t(raw):bits==8?(long long)int8_t(raw):(long long)int32_t(raw);
                std::snprintf(buffer,sizeof buffer,(spec+"lld").c_str(),value);out+=buffer;break;
            }
            case 'u':case 'x':case 'X':case 'o': {
                uint64_t raw=next();
                unsigned long long value=bits==64?raw:bits==16?uint16_t(raw):bits==8?uint8_t(raw):uint32_t(raw);
                std::snprintf(buffer,sizeof buffer,(spec+"ll"+conversion).c_str(),value);out+=buffer;break;
            }
            case 'p': {
                // msvcrt prints pointers as 16 uppercase hex digits.
                std::snprintf(buffer,sizeof buffer,"%016llX",(unsigned long long)next());out+=buffer;break;
            }
            case 'c':case 'C': {
                auto value=uint32_t(next());
                if(wide||conversion=='C')value&=0xffff;
                out+=char(value<0x80?value:'?');break;
            }
            case 's':case 'S': {
                auto pointer=reinterpret_cast<const void*>(next());
                std::string value;
                if(!pointer)value="(null)";
                else if(wide||conversion=='S'){auto w=static_cast<const uint16_t*>(pointer);value=utf8(w,length(w));}
                else value=static_cast<const char*>(pointer);
                std::snprintf(buffer,sizeof buffer,(spec+"s").c_str(),value.c_str());out+=buffer;break;
            }
            case 'f':case 'F':case 'e':case 'E':case 'g':case 'G':case 'a':case 'A': {
                uint64_t raw=next();double value;std::memcpy(&value,&raw,8);
                std::snprintf(buffer,sizeof buffer,(spec+conversion).c_str(),value);out+=buffer;break;
            }
            case 'n':next();break;   // never written through
            default:out.append(start,p);break;
        }
    }
    return out;
}

thread_local int32_t lastErrno=0;
std::recursive_mutex crtLocks[64];
std::mutex environmentLock;
}

// The environment the DLLs see through getenv and GetEnvironmentVariableA
// (Kernel32.cpp): empty until they set something.
namespace azimuth::win32 {
std::vector<std::pair<std::string,std::string>>& dllEnvironment(std::unique_lock<std::mutex>& lock) {
    static std::vector<std::pair<std::string,std::string>> values;
    lock=std::unique_lock<std::mutex>(environmentLock);
    return values;
}
}

// ---- Memory and strings ------------------------------------------------------
// The host's allocator (HostHeap.h): big blocks and blocks malloc refuses
// come from mmap.
std::string azimuth::win32::repeatedAudioReport(){
    auto counts=repeatedAudio.take();
    return "Avisos de audio: "+std::to_string(counts.occurrences)+" repetidos XMA, "+std::to_string(counts.suppressed)+" compactados (~10 s)";
}
extern "C" void* win_malloc(uint64_t size){void* b=azimuth::heapAlloc(size,16,false);if(!b)lastErrno=ENOMEM;return b;}
extern "C" void* win_calloc(uint64_t count,uint64_t size) {
    if(count&&size>SIZE_MAX/count){lastErrno=ENOMEM;return nullptr;}
    void* b=azimuth::heapAlloc(count*size,16,true);if(!b)lastErrno=ENOMEM;return b;
}
extern "C" void win_free(void* block){azimuth::heapFree(block);}
extern "C" void* win_realloc(void* block,uint64_t size) {
    if(!block)return win_malloc(size);
    if(!size){azimuth::heapFree(block);return nullptr;}
    size_t known=azimuth::heapUsable(block);
    if(size<=known)return block;
    void* grown=azimuth::heapAlloc(size,16,false);
    if(!grown){lastErrno=ENOMEM;return nullptr;}
    std::memcpy(grown,block,known<size?known:size);
    azimuth::heapFree(block);
    return grown;
}
extern "C" void* win__aligned_malloc(uint64_t size,uint64_t alignment) {
    if(alignment<sizeof(void*))alignment=sizeof(void*);
    void* b=azimuth::heapAlloc(size,alignment,false);
    if(!b)lastErrno=(alignment>4096||(alignment&(alignment-1)))?EINVAL:ENOMEM;
    return b;
}
extern "C" void win__aligned_free(void* block){azimuth::heapFree(block);}
extern "C" void* win_memchr(const void* block,int32_t value,uint64_t size){return const_cast<void*>(std::memchr(block,value,size));}
extern "C" int32_t win_memcmp(const void* a,const void* b,uint64_t size){return std::memcmp(a,b,size);}
extern "C" void* win_memcpy(void* to,const void* from,uint64_t size){return trackedMemcpy(to,from,size);}
extern "C" void* win_memmove(void* to,const void* from,uint64_t size){return trackedMemmove(to,from,size);}
extern "C" void* win_memset(void* to,int32_t value,uint64_t size){return trackedMemset(to,value,size);}
extern "C" char* win_strchr(const char* text,int32_t c){return const_cast<char*>(std::strchr(text,c));}
extern "C" char* win_strrchr(const char* text,int32_t c){return const_cast<char*>(std::strrchr(text,c));}
extern "C" char* win_strstr(const char* text,const char* part){return const_cast<char*>(std::strstr(text,part));}
extern "C" int32_t win_strcmp(const char* a,const char* b){return std::strcmp(a,b);}
extern "C" int32_t win_strncmp(const char* a,const char* b,uint64_t size){return std::strncmp(a,b,size);}
extern "C" int32_t win_strcoll(const char* a,const char* b){return std::strcmp(a,b);}   // "C" locale
extern "C" char* win_strcpy(char* to,const char* from){return std::strcpy(to,from);}
extern "C" char* win_strncpy(char* to,const char* from,uint64_t size){return std::strncpy(to,from,size);}
extern "C" char* win_strncat(char* to,const char* from,uint64_t size){return std::strncat(to,from,size);}
extern "C" uint64_t win_strlen(const char* text){return std::strlen(text);}
extern "C" uint64_t win_strxfrm(char* to,const char* from,uint64_t size) {
    auto needed=std::strlen(from);
    if(to&&size>needed)std::memcpy(to,from,needed+1);
    return needed;
}
extern "C" char* win_strerror(int32_t error){return std::strerror(error);}
// struct tm has the same nine ints on both sides.
extern "C" uint64_t win_strftime(char* to,uint64_t size,const char* format,const void* time){return std::strftime(to,size,format,static_cast<const std::tm*>(time));}
extern "C" int32_t win_strtol(const char* text,char** end,int32_t base) {
    errno=0;long long value=std::strtoll(text,end,base);
    if(value>INT32_MAX){lastErrno=ERANGE;return INT32_MAX;}
    if(value<INT32_MIN){lastErrno=ERANGE;return INT32_MIN;}
    if(errno)lastErrno=errno;
    return int32_t(value);
}
extern "C" uint32_t win_strtoul(const char* text,char** end,int32_t base) {
    errno=0;unsigned long long value=std::strtoull(text,end,base);
    if(value>UINT32_MAX&&value<~0ull-UINT32_MAX){lastErrno=ERANGE;return UINT32_MAX;}
    if(errno)lastErrno=errno;
    return uint32_t(value);
}
extern "C" int64_t win__strtoi64(const char* text,char** end,int32_t base){errno=0;auto v=std::strtoll(text,end,base);if(errno)lastErrno=errno;return v;}
extern "C" uint64_t win__strtoui64(const char* text,char** end,int32_t base){errno=0;auto v=std::strtoull(text,end,base);if(errno)lastErrno=errno;return v;}
namespace {bool byte(int32_t c){return c>=0&&c<256;}}
extern "C" int32_t win_tolower(int32_t c){return byte(c)?std::tolower(c):c;}
extern "C" int32_t win_isalnum(int32_t c){return byte(c)&&std::isalnum(c);}
extern "C" int32_t win_isalpha(int32_t c){return byte(c)&&std::isalpha(c);}
extern "C" int32_t win_isprint(int32_t c){return byte(c)&&std::isprint(c);}
extern "C" int32_t win_isspace(int32_t c){return byte(c)&&std::isspace(c);}
extern "C" int32_t win_isxdigit(int32_t c){return byte(c)&&std::isxdigit(c);}
extern "C" uint64_t win_wcslen(const uint16_t* text){return length(text);}
extern "C" int32_t win_wcscoll(const uint16_t* a,const uint16_t* b) {
    while(*a&&*a==*b){++a;++b;}
    return *a<*b?-1:*a>*b?1:0;
}
extern "C" uint64_t win_wcsxfrm(uint16_t* to,const uint16_t* from,uint64_t size) {
    auto needed=length(from);
    if(to&&size>needed)std::memcpy(to,from,(needed+1)*2);
    return needed;
}
extern "C" uint64_t win_wcsftime(uint16_t* to,uint64_t size,const uint16_t* format,const void* time) {
    char narrow[512];std::string f=utf8(format,length(format));
    auto got=std::strftime(narrow,sizeof narrow,f.c_str(),static_cast<const std::tm*>(time));
    if(!got||got>=size)return 0;
    for(size_t n=0;n<=got;++n)to[n]=uint8_t(narrow[n]);
    return got;
}
extern "C" uint16_t win_towlower(uint16_t c){return c>='A'&&c<='Z'?uint16_t(c+32):c;}
extern "C" uint16_t win_towupper(uint16_t c){return c>='a'&&c<='z'?uint16_t(c-32):c;}
// _UPPER 1, _LOWER 2, _DIGIT 4, _SPACE 8, _PUNCT 0x10, _CONTROL 0x20, _BLANK 0x40, _HEX 0x80, _ALPHA 0x100.
extern "C" int32_t win_iswctype(uint16_t c,uint16_t mask) {
    if(c>=0x80)return 0;
    int32_t bits=0;
    if(std::isupper(c))bits|=0x1|0x100;
    if(std::islower(c))bits|=0x2|0x100;
    if(std::isdigit(c))bits|=0x4;
    if(std::isspace(c))bits|=0x8;
    if(std::ispunct(c))bits|=0x10;
    if(std::iscntrl(c))bits|=0x20;
    if(c==' '||c=='\t')bits|=0x40;
    if(std::isxdigit(c))bits|=0x80;
    return bits&mask;
}
// The comparator is Windows code: the order is computed on indices, then applied.
extern "C" void win_qsort(void* base,uint64_t count,uint64_t size,const void* compare) {
    if(count<2||!size)return;
    auto bytes=static_cast<uint8_t*>(base);
    std::vector<uint64_t> order(count);for(uint64_t n=0;n<count;++n)order[n]=n;
    std::stable_sort(order.begin(),order.end(),[&](uint64_t a,uint64_t b){return guestCallCompare(compare,bytes+a*size,bytes+b*size)<0;});
    std::vector<uint8_t> sorted(count*size);
    for(uint64_t n=0;n<count;++n)std::memcpy(sorted.data()+n*size,bytes+order[n]*size,size);
    std::memcpy(bytes,sorted.data(),sorted.size());
}
extern "C" char* win_getenv(const char* name) {
    std::unique_lock<std::mutex> lock;
    for(auto& v:dllEnvironment(lock))if(v.first==name)return &v.second[0];
    return nullptr;
}
extern "C" char* win_setlocale(int32_t,const char*){static char c[]="C";return c;}
// struct lconv: ten char* fields (decimal_point first), eight chars in one
// 8-byte slot, then the eight wide strings of newer CRTs; every string is
// empty but the decimal point.
extern "C" void* win_localeconv(void) {
    static char point[]=".",empty[]="";
    static void* conv[24]={point,empty,empty,empty,empty,empty,empty,empty,empty,empty};
    static uint16_t widePoint[]={'.',0},wideEmpty[]={0};
    static bool filled=[]{
        std::memset(&conv[10],0x7f,8);   // the eight char fields: CHAR_MAX ("not available")
        conv[11]=widePoint;for(int n=12;n<19;++n)conv[n]=wideEmpty;
        return true;
    }();
    (void)filled;
    return conv;
}
extern "C" uint32_t win____lc_codepage_func(void){return 0;}   // "C" locale
extern "C" int32_t win____mb_cur_max_func(void){return 1;}
// The guest CRT uses the stateless single-byte C locale. Windows wchar_t
// is 16 bits, so these cannot delegate to the host wide-character ABI.
extern "C" uint64_t win_mbrtowc(uint16_t* out,const char* src,uint64_t count,void*) {
    if(!src)return 0;
    if(!count)return uint64_t(-2);
    if(out)*out=static_cast<uint8_t>(*src);
    return *src?1:0;
}
extern "C" uint64_t win_mbrlen(const char* src,uint64_t count,void* state) {
    return win_mbrtowc(nullptr,src,count,state);
}
extern "C" int32_t win__mbtowc_l(uint16_t* out,const char* src,uint64_t count,void*) {
    if(!count)return 0;
    return int32_t(win_mbrtowc(out,src,count,nullptr));
}
extern "C" uint64_t win_mbsrtowcs(uint16_t* out,const char** src,uint64_t count,void*) {
    if(!src||!*src){lastErrno=EINVAL;return UINT64_MAX;}
    if(!out)return std::strlen(*src);
    for(uint64_t i=0;i<count;++i) {
        out[i]=static_cast<uint8_t>((*src)[i]);
        if(!out[i]){*src=nullptr;return i;}
    }
    *src+=count;
    return count;
}
extern "C" uint64_t win_wcrtomb(char* out,uint16_t wc,void*) {
    if(!out)return 1;
    if(wc>255){lastErrno=42;return UINT64_MAX;} // Windows EILSEQ
    *out=static_cast<char>(wc);
    return 1;
}
extern "C" int32_t win_wcrtomb_s(uint64_t* written,char* out,uint64_t size,uint16_t wc,void* state) {
    if(written)*written=-1;
    if(!out&&size)return lastErrno=EINVAL;
    if(out&&!size)return lastErrno=ERANGE;
    if(win_wcrtomb(out,wc,state)==UINT64_MAX)return lastErrno;
    if(written)*written=1;
    return 0;
}
extern "C" int32_t* win__errno(void){return &lastErrno;}

// ---- Startup and errors -------------------------------------------------------
extern "C" void win__initterm(void* const* first,void* const* last) {
    for(;first<last;++first)if(*first)guestCallVoid(*first);
}
extern "C" void win__amsg_exit(int32_t code){stopGuest("msvcrt _amsg_exit("+std::to_string(code)+") numa DLL carregada");}
extern "C" void win_abort(void){stopGuest("abort() numa DLL carregada");}
extern "C" void win__assert(const char* message,const char* file,uint32_t line) {
    stopGuest(std::string("assert numa DLL carregada: ")+(message?message:"?")+" ("+(file?file:"?")+":"+std::to_string(line)+")");
}
extern "C" void win__lock(int32_t lock){crtLocks[uint32_t(lock)%64].lock();}
extern "C" void win__unlock(int32_t lock){crtLocks[uint32_t(lock)%64].unlock();}

// ---- Streams ----------------------------------------------------------------
extern "C" void* win___iob_func(void){return standardFiles;}
extern "C" void* win_fopen(const char* path,const char* windowsMode) {
    auto host=pathFor(utf16(path));
    if(host.empty()){lastErrno=ENOENT;log(std::string("msvcrt fopen fora das unidades: ")+path);return nullptr;}
    FILE* file=std::fopen(host.c_str(),mode(windowsMode).c_str());
    if(!file)lastErrno=errno;
    return file;
}
extern "C" void* win__wfopen(const uint16_t* path,const uint16_t* windowsMode) {
    auto narrowMode=utf8(windowsMode,length(windowsMode));
    auto host=pathFor(fromGuest(path));
    if(host.empty()){lastErrno=ENOENT;log("msvcrt _wfopen fora das unidades: "+utf8(path,length(path)));return nullptr;}
    FILE* file=std::fopen(host.c_str(),mode(narrowMode.c_str()).c_str());
    if(!file)lastErrno=errno;
    return file;
}
extern "C" void* win__fdopen(int32_t fd,const char* windowsMode){return fdopen(fd,mode(windowsMode).c_str());}
extern "C" int32_t win_fclose(void* file){return logStream(file)||file==standardFiles[0]?0:std::fclose(hostFile(file));}
extern "C" int32_t win_fflush(void* file){return !file||logStream(file)?0:std::fflush(hostFile(file));}
extern "C" uint64_t win_fwrite(const void* data,uint64_t size,uint64_t count,void* file) {
    if(auto s=logStream(file)){toLog(*s,static_cast<const char*>(data),size*count);return count;}
    return std::fwrite(data,size,count,hostFile(file));
}
extern "C" int32_t win_fputc(int32_t c,void* file){char b=char(c);return win_fwrite(&b,1,1,file)==1?uint8_t(b):-1;}
extern "C" int32_t win_putc(int32_t c,void* file){return win_fputc(c,file);}
extern "C" int32_t win_fputs(const char* text,void* file){auto n=std::strlen(text);return win_fwrite(text,1,n,file)==n?0:-1;}
extern "C" uint64_t win_fread(void* data,uint64_t size,uint64_t count,void* file){
    if(logStream(file)||!size||!count)return 0;
    if(count>~uint64_t(0)/size){lastErrno=EINVAL;return 0;}
    auto bytes=size*count;
    if(!watchedBuffer(data,bytes))return std::fread(data,size,count,hostFile(file));
    WatchedIoBuffer bounce;uint64_t total=0;
    while(total<bytes){
        auto step=size_t(std::min<uint64_t>(bytes-total,bounce.capacity()));
        auto began=fastMonotonicNs();
        auto got=std::fread(bounce.data(),1,step,hostFile(file));int saved=errno;
        auto readDone=fastMonotonicNs();
        if(got)copyToWatched(static_cast<char*>(data)+total,bounce.data(),got);
        auto copied=fastMonotonicNs();recordWatchedIo(got,uint64_t(readDone-began),uint64_t(copied-readDone),true);
        errno=saved;
        total+=got;if(got<step)break;
    }
    return total/size;
}
extern "C" int32_t win_getc(void* file){return logStream(file)?-1:std::fgetc(hostFile(file));}
extern "C" int32_t win_ungetc(int32_t c,void* file){return logStream(file)?-1:std::ungetc(c,hostFile(file));}
extern "C" char* win_fgets(char* text,int32_t size,void* file){return logStream(file)?nullptr:std::fgets(text,size,hostFile(file));}
extern "C" int32_t win_fseek(void* file,int32_t offset,int32_t origin){return logStream(file)?-1:std::fseek(hostFile(file),offset,origin);}
extern "C" int32_t win_ftell(void* file) {
    if(logStream(file))return -1;
    long position=std::ftell(hostFile(file));
    return position>INT32_MAX?-1:int32_t(position);
}
extern "C" void win_rewind(void* file){if(!logStream(file))std::rewind(hostFile(file));}
extern "C" int32_t win_fgetpos(void* file,int64_t* position) {
    if(logStream(file))return -1;
    long at=std::ftell(hostFile(file));if(at<0)return -1;
    *position=at;return 0;
}
extern "C" int32_t win_fsetpos(void* file,const int64_t* position){return logStream(file)?-1:std::fseek(hostFile(file),long(*position),SEEK_SET);}
// _IOFBF 0, _IOLBF 0x40, _IONBF 4.
extern "C" int32_t win_setvbuf(void* file,char* buffer,int32_t windowsMode,uint64_t size) {
    if(logStream(file))return 0;
    int hostMode=windowsMode==4?_IONBF:windowsMode==0x40?_IOLBF:_IOFBF;
    return std::setvbuf(hostFile(file),buffer,hostMode,size);
}
extern "C" int32_t win__fileno(void* file) {
    if(file==standardFiles[0])return 0;
    if(file==standardFiles[1])return 1;
    if(file==standardFiles[2])return 2;
    return fileno(hostFile(file));
}
extern "C" int32_t win_fputws(const uint16_t* text, void* file) {
    if(!text)return -1;
    auto bytes=utf8(text,length(text));
    return win_fwrite(bytes.data(),1,bytes.size(),file)==bytes.size()?0:-1;
}
extern "C" uint16_t* win_fgetws(uint16_t* text, int32_t size, void* file) {
    if(!text||size<=0)return nullptr;
    int32_t used=0;
    while(used<size-1) {
        auto c=win_getwc(file);
        if(c==0xffff) {
            if(!used||std::ferror(hostFile(file)))return nullptr;
            break;
        }
        text[used++]=c;
        if(c=='\n')break;
    }
    text[used]=0;
    return text;
}
extern "C" int64_t win__ftelli64(void* file) {
    return logStream(file)?-1:std::ftell(hostFile(file));
}
extern "C" void win_setbuf(void* file, char* buffer) {
    win_setvbuf(file,buffer,buffer?0:4,512);
}
extern "C" uint16_t win_fputwc(uint16_t c,void* file) {
    auto text=utf8(&c,1);
    return win_fwrite(text.data(),1,text.size(),file)==text.size()?c:0xffff;
}
extern "C" uint16_t win_putwc(uint16_t c,void* file){return win_fputwc(c,file);}
extern "C" uint16_t win_getwc(void* file){int c=win_getc(file);return c<0?0xffff:uint16_t(c);}
extern "C" uint16_t win_ungetwc(uint16_t c,void* file){return win_ungetc(c<0x80?c:'?',file)<0?0xffff:c;}
extern "C" int32_t win_vfprintf(void* file,const char* text,const void* arguments) {
    auto out=format(text,static_cast<const uint64_t*>(arguments));
    return win_fwrite(out.data(),1,out.size(),file)==out.size()?int32_t(out.size()):-1;
}

// ---- Descriptors ------------------------------------------------------------
// _O_WRONLY 1, _O_RDWR 2, _O_APPEND 8, _O_CREAT 0x100, _O_TRUNC 0x200, _O_EXCL 0x400.
extern "C" int32_t win__open(const char* path,int32_t flags,int32_t mode) {
    auto host=pathFor(utf16(path));
    if(host.empty()){lastErrno=ENOENT;log(std::string("msvcrt _open fora das unidades: ")+path);return -1;}
    int hostFlags=(flags&2)?O_RDWR:(flags&1)?O_WRONLY:O_RDONLY;
    if(flags&8)hostFlags|=O_APPEND;
    if(flags&0x100)hostFlags|=O_CREAT;
    if(flags&0x200)hostFlags|=O_TRUNC;
    if(flags&0x400)hostFlags|=O_EXCL;
    int fd=::open(host.c_str(),hostFlags,(mode&0x80)?0666:0444);
    if(fd<0)lastErrno=errno;
    return fd;
}
extern "C" int32_t win__close(int32_t fd){return fd<=2?0:(::close(fd));}
extern "C" int32_t win__read(int32_t fd,void* data,uint32_t size){auto got=watchedRead(fd,data,size);if(got<0)lastErrno=errno;return int32_t(got);}
extern "C" int32_t win__write(int32_t fd,const void* data,uint32_t size) {
    if(fd==1||fd==2){toLog(fd==1?outStream:errStream,static_cast<const char*>(data),size);return int32_t(size);}
    auto put=::write(fd,data,size);if(put<0)lastErrno=errno;return int32_t(put);
}
extern "C" int64_t win__lseeki64(int32_t fd,int64_t offset,int32_t origin){auto at=::lseek(fd,offset,origin);if(at<0)lastErrno=errno;return at;}
extern "C" int64_t win__filelengthi64(int32_t fd){struct stat st;if(::fstat(fd,&st)){lastErrno=errno;return -1;}return st.st_size;}
// struct _stat64: dev u32, ino u16, mode u16, nlink i16, uid i16, gid i16,
// rdev u32 at 16, size i64 at 24, atime/mtime/ctime i64 at 32/40/48.
extern "C" int32_t win__fstat64(int32_t fd,void* status) {
    struct stat st;
    if(::fstat(fd,&st)){lastErrno=errno;return -1;}
    auto p=static_cast<uint8_t*>(status);std::memset(p,0,56);
    uint16_t m=S_ISDIR(st.st_mode)?0x4000:S_ISREG(st.st_mode)?0x8000:0x2000;
    m|=0x100;if(st.st_mode&S_IWUSR)m|=0x80;
    int64_t size=st.st_size,at=st.st_atime,mt=st.st_mtime,ct=st.st_ctime;int16_t links=1;
    std::memcpy(p+6,&m,2);std::memcpy(p+8,&links,2);
    std::memcpy(p+24,&size,8);std::memcpy(p+32,&at,8);std::memcpy(p+40,&mt,8);std::memcpy(p+48,&ct,8);
    return 0;
}

// ---- For xg_x.dll, the game's graphics library (title 0.63) ------------------
// vsprintf_s: the whole text, or an empty buffer and -1 when it does not fit
// (the CRT's invalid-parameter handler would end the process instead).
extern "C" int32_t win_vsprintf_s(char* buffer,uint64_t size,const char* text,const void* arguments) {
    if(!buffer||!size||!text)return -1;
    auto out=format(text,static_cast<const uint64_t*>(arguments));
    if(out.size()+1>size){buffer[0]=0;return -1;}
    std::memcpy(buffer,out.c_str(),out.size()+1);return int32_t(out.size());
}
extern "C" double win_sqrt(double value){return std::sqrt(value);}
// Structured exception filters run only while an exception is dispatched,
// which the host does not do yet: they let it pass on.
extern "C" int32_t win___C_specific_handler(void*,void*,void*,void*){return 1;}   // ExceptionContinueSearch
extern "C" int32_t win__XcptFilter(uint32_t,void*){return 0;}                     // EXCEPTION_CONTINUE_SEARCH

// ---- The Universal CRT's own entry points (title 1.03) ----------------------
// FFmpeg's DLLs (avutil-60, avcodec-62, which the engine loads for SHAPE's
// audio) are built against the UCRT: their api-ms-win-crt-* imports are served
// here with msvcrt's (Kernel32.cpp and Modules.cpp map the names).
namespace {
// _onexit_table_t: first, last, end (arrays of _PVFV).
struct OnexitTable {void** first;void** last;void** end;};
std::mutex onexitLock;
OnexitTable processExit{};
int32_t registerOnexit(OnexitTable* table,void* function) {
    std::lock_guard<std::mutex> guard(onexitLock);
    size_t used=size_t(table->last-table->first),size=size_t(table->end-table->first);
    if(used==size) {
        size_t bigger=size?size*2:8;
        auto fresh=static_cast<void**>(azimuth::heapAlloc(bigger*sizeof(void*),16,true));
        if(!fresh)return -1;
        if(used)std::memcpy(fresh,table->first,used*sizeof(void*));
        if(table->first)azimuth::heapFree(table->first);
        table->first=fresh;table->last=fresh+used;table->end=fresh+bigger;
    }
    *table->last++=function;
    return 0;
}
int32_t argc=1;
char programName[]="azimuth.exe";
char* argvNarrow[]={programName,nullptr};
char16_t programNameWide[]=u"azimuth.exe";
char16_t* argvWide[]={programNameWide,nullptr};
char** environNarrow=nullptr;uint16_t** environWide=nullptr;
int32_t windowsDaylight=0,timezoneSeconds=0;
char tzStandard[]="UTC",tzDaylight[]="UTC";
char* tzNames[]={tzStandard,tzDaylight};
// The UCRT's printf options: _CRT_INTERNAL_PRINTF_STANDARD_SNPRINTF_BEHAVIOR.
constexpr uint64_t StandardSnprintf=2;
// struct tm on Windows: nine ints.
void toWindowsTm(const std::tm& t,void* out) {
    int32_t v[9]={t.tm_sec,t.tm_min,t.tm_hour,t.tm_mday,t.tm_mon,t.tm_year,t.tm_wday,t.tm_yday,t.tm_isdst};
    std::memcpy(out,v,sizeof v);
}
std::tm fromWindowsTm(const void* in) {
    int32_t v[9];std::memcpy(v,in,sizeof v);
    std::tm t{};t.tm_sec=v[0];t.tm_min=v[1];t.tm_hour=v[2];t.tm_mday=v[3];t.tm_mon=v[4];t.tm_year=v[5];t.tm_wday=v[6];t.tm_yday=v[7];t.tm_isdst=v[8];
    return t;
}
// A wide printf format as a narrow one: %s and %c take wide arguments there.
std::string narrowWideFormat(const uint16_t* text) {
    std::string out=utf8(text,length(text)),fixed;
    for(size_t n=0;n<out.size();++n) {
        fixed+=out[n];
        if(out[n]!='%')continue;
        size_t m=n+1;
        while(m<out.size()&&std::strchr("-+ #0'.*0123456789",out[m]))fixed+=out[m++];
        if(m<out.size()&&(out[m]=='s'||out[m]=='c'))fixed+='l';
        n=m-1;
    }
    return fixed;
}
}
extern "C" void* win___acrt_iob_func(uint32_t index){return index<3?standardFiles[index]:nullptr;}
extern "C" int32_t win___stdio_common_vfprintf(uint64_t,void* file,const char* text,void*,const void* arguments) {
    return win_vfprintf(file,text,arguments);
}
extern "C" int32_t win___stdio_common_vfwprintf(uint64_t,void* file,const uint16_t* text,void*,const void* arguments) {
    if(!text)return -1;
    auto narrow=narrowWideFormat(text);
    return win_vfprintf(file,narrow.c_str(),arguments);
}
extern "C" int32_t win___stdio_common_vsprintf(uint64_t options,char* buffer,uint64_t count,const char* text,void*,const void* arguments) {
    if(!text)return -1;
    auto out=format(text,static_cast<const uint64_t*>(arguments));
    if(!buffer||!count)return int32_t(out.size());
    if(out.size()<count){std::memcpy(buffer,out.c_str(),out.size()+1);return int32_t(out.size());}
    if(options&StandardSnprintf){std::memcpy(buffer,out.data(),count-1);buffer[count-1]=0;return int32_t(out.size());}
    std::memcpy(buffer,out.data(),count);
    return -1;
}
// sscanf with a Windows va_list of pointers: each conversion is read by the
// host's sscanf from where the last one stopped (%n gives how far).
extern "C" int32_t win___stdio_common_vsscanf(uint64_t,const char* input,uint64_t count,const char* text,void*,const void* arguments) {
    if(!input||!text)return -1;
    std::string source(input,count==~0ull?std::strlen(input):std::min<uint64_t>(count,std::strlen(input)));
    auto args=static_cast<const uint64_t*>(arguments);
    size_t at=0;int32_t assigned=0;
    for(auto p=text;*p;) {
        if(std::isspace(uint8_t(*p))){while(at<source.size()&&std::isspace(uint8_t(source[at])))++at;++p;continue;}
        if(*p!='%'||p[1]=='%') {
            char want=*p=='%'?'%':*p;p+=*p=='%'?2:1;
            if(at>=source.size()||source[at]!=want)return assigned;
            ++at;continue;
        }
        std::string spec="%";++p;
        bool skip=false;if(*p=='*'){skip=true;spec+='*';++p;}
        while(std::isdigit(uint8_t(*p)))spec+=*p++;
        int bits=32;bool isDouble=false;
        for(;;) {
            if(p[0]=='l'&&p[1]=='l'){bits=64;p+=2;}
            else if(p[0]=='I'&&p[1]=='6'&&p[2]=='4'){bits=64;p+=3;}
            else if(*p=='l'){bits=32;isDouble=true;++p;}   // long is 32 bits; %lf is a double
            else if(p[0]=='h'&&p[1]=='h'){bits=8;p+=2;}
            else if(*p=='h'){bits=16;++p;}
            else if(*p=='z'||*p=='j'||*p=='t'||*p=='I'){bits=64;++p;}
            else break;
        }
        char conversion=*p++;
        if(!conversion)break;
        std::string piece=source.substr(at);int used=0;
        if(conversion=='n'){if(!skip)*reinterpret_cast<int32_t*>(*args++)=int32_t(at);continue;}
        if(std::strchr("diuxXo",conversion)) {
            long long value=0;unsigned long long uvalue=0;bool isSigned=conversion=='d'||conversion=='i';
            int got=isSigned?std::sscanf(piece.c_str(),(spec+"ll"+conversion+"%n").c_str(),&value,&used)
                            :std::sscanf(piece.c_str(),(spec+"ll"+conversion+"%n").c_str(),&uvalue,&used);
            if(got<1)return assigned?assigned:(at>=source.size()?-1:0);
            if(!isSigned)value=(long long)uvalue;
            if(!skip) {
                void* to=reinterpret_cast<void*>(*args++);
                if(bits==64)std::memcpy(to,&value,8);else if(bits==16){int16_t v=int16_t(value);std::memcpy(to,&v,2);}
                else if(bits==8){int8_t v=int8_t(value);std::memcpy(to,&v,1);}else{int32_t v=int32_t(value);std::memcpy(to,&v,4);}
                ++assigned;
            }
        }else if(std::strchr("feEgGaA",conversion)) {
            double value=0;
            if(std::sscanf(piece.c_str(),(spec+"l"+conversion+"%n").c_str(),&value,&used)<1)return assigned?assigned:(at>=source.size()?-1:0);
            if(!skip){void* to=reinterpret_cast<void*>(*args++);if(isDouble)std::memcpy(to,&value,8);else{float f=float(value);std::memcpy(to,&f,4);}++assigned;}
        }else if(conversion=='s'||conversion=='c'||conversion=='[') {
            std::string set;
            if(conversion=='[') {
                set="[";if(*p=='^')set+=*p++;if(*p==']')set+=*p++;
                while(*p&&*p!=']')set+=*p++;
                if(*p)set+=*p++;
            }
            std::string fmt=spec+(conversion=='['?set:std::string(1,conversion))+"%n";
            std::vector<char> storage(piece.size()+2,0);
            if(std::sscanf(piece.c_str(),fmt.c_str(),storage.data(),&used)<1)return assigned?assigned:(at>=source.size()?-1:0);
            if(!skip) {
                auto to=reinterpret_cast<char*>(*args++);
                size_t n=conversion=='c'?size_t(used):std::strlen(storage.data())+1;
                std::memcpy(to,storage.data(),n);++assigned;
            }
        }else return assigned;
        at+=size_t(used);
    }
    return assigned;
}
extern "C" void* win__get_osfhandle(int32_t){return reinterpret_cast<void*>(intptr_t(-1));}
extern "C" int32_t win__isatty(int32_t){return 0;}
extern "C" int32_t win__sopen(const char* path,int32_t flags,int32_t,int32_t mode){return win__open(path,flags,mode);}
extern "C" int32_t win__wsopen(const uint16_t* path,int32_t flags,int32_t,int32_t mode) {
    if(!path)return -1;
    auto narrow=utf8(path,length(path));
    return win__open(narrow.c_str(),flags,mode);
}
extern "C" int32_t* win___p___argc(void){return &argc;}
extern "C" char*** win___p___argv(void){static char** p=argvNarrow;return &p;}
extern "C" uint16_t*** win___p___wargv(void){static auto p=reinterpret_cast<uint16_t**>(argvWide);return &p;}
extern "C" char*** win___p__environ(void) {
    if(!environNarrow){environNarrow=static_cast<char**>(azimuth::heapAlloc(sizeof(char*),16,true));}
    return &environNarrow;
}
extern "C" uint16_t*** win___p__wenviron(void) {
    if(!environWide){environWide=static_cast<uint16_t**>(azimuth::heapAlloc(sizeof(uint16_t*),16,true));}
    return &environWide;
}
extern "C" int32_t win__configure_narrow_argv(int32_t){return 0;}
extern "C" int32_t win__configure_wide_argv(int32_t){return 0;}
extern "C" int32_t win__initialize_narrow_environment(void){return 0;}
extern "C" int32_t win__initialize_wide_environment(void){return 0;}
extern "C" int32_t win__initialize_onexit_table(void* table) {
    if(!table)return -1;
    std::memset(table,0,sizeof(OnexitTable));return 0;
}
extern "C" int32_t win__register_onexit_function(void* table,void* function) {
    if(!table||!function)return -1;
    return registerOnexit(static_cast<OnexitTable*>(table),function);
}
// The table's functions, last registered first (a DLL detaching).
extern "C" int32_t win__execute_onexit_table(void* table) {
    if(!table)return -1;
    OnexitTable t;
    {std::lock_guard<std::mutex> guard(onexitLock);t=*static_cast<OnexitTable*>(table);std::memset(table,0,sizeof t);}
    for(auto f=t.last;f>t.first;)guestCallVoid(*--f);
    if(t.first)azimuth::heapFree(t.first);
    return 0;
}
// Process exit never comes (the console ends the title): kept, never run.
extern "C" int32_t win__crt_atexit(void* function){return function?registerOnexit(&processExit,function):-1;}
extern "C" int32_t win__crt_at_quick_exit(void*){return 0;}
extern "C" int32_t win__set_new_mode(int32_t){return 0;}
extern "C" void win__exit(int32_t code){stopGuest("_exit("+std::to_string(code)+") numa DLL carregada");}
extern "C" uint64_t win__beginthreadex(void* security,uint32_t stack,void* start,void* argument,uint32_t flags,uint32_t* id) {
    return reinterpret_cast<uint64_t>(win_CreateThread(security,stack,start,argument,flags,id));
}
extern "C" void* win__aligned_realloc(void* block,uint64_t size,uint64_t alignment) {
    if(!block)return win__aligned_malloc(size,alignment);
    if(!size){win__aligned_free(block);return nullptr;}
    void* fresh=win__aligned_malloc(size,alignment);
    if(!fresh)return nullptr;
    std::memcpy(fresh,block,std::min<uint64_t>(size,azimuth::heapUsable(block)));
    win__aligned_free(block);
    return fresh;
}
// Math (doubles pass in XMM registers both ways; the adapters keep them).
extern "C" double win_acos(double x){return std::acos(x);}
extern "C" double win_asin(double x){return std::asin(x);}
extern "C" double win_atan(double x){return std::atan(x);}
extern "C" double win_atan2(double y,double x){return std::atan2(y,x);}
extern "C" double win_cos(double x){return std::cos(x);}
extern "C" double win_cosh(double x){return std::cosh(x);}
extern "C" double win_exp(double x){return std::exp(x);}
extern "C" double win_exp2(double x){return std::exp2(x);}
extern "C" double win_fabs(double x){return std::fabs(x);}
extern "C" double win_floor(double x){return std::floor(x);}
extern "C" double win_fmax(double x,double y){return std::fmax(x,y);}
extern "C" double win_frexp(double x,int32_t* exponent){int e=0;double m=std::frexp(x,&e);if(exponent)*exponent=e;return m;}
extern "C" double win_hypot(double x,double y){return std::hypot(x,y);}
extern "C" double win_log(double x){return std::log(x);}
extern "C" double win_log10(double x){return std::log10(x);}
extern "C" double win_pow(double x,double y){return std::pow(x,y);}
extern "C" double win_round(double x){return std::round(x);}
extern "C" float win_roundf(float x){return std::round(x);}
extern "C" double win_sin(double x){return std::sin(x);}
extern "C" float win_sinf(float x){return std::sin(x);}
extern "C" double win_sinh(double x){return std::sinh(x);}
extern "C" double win_tan(double x){return std::tan(x);}
extern "C" double win_tanh(double x){return std::tanh(x);}
// Strings and conversions.
extern "C" uint64_t win_strcspn(const char* text,const char* set){return std::strcspn(text,set);}
extern "C" uint64_t win_strspn(const char* text,const char* set){return std::strspn(text,set);}
extern "C" uint16_t* win_wcscpy(uint16_t* to,const uint16_t* from){size_t n=length(from);std::memcpy(to,from,(n+1)*2);return to;}
extern "C" uint16_t* win_wcscat(uint16_t* to,const uint16_t* from){win_wcscpy(to+length(to),from);return to;}
extern "C" double win_strtod(const char* text,char** end){errno=0;double v=std::strtod(text,end);if(errno)lastErrno=errno;return v;}
extern "C" int64_t win_strtoll(const char* text,char** end,int32_t base){return win__strtoi64(text,end,base);}
extern "C" uint64_t win_strtoull(const char* text,char** end,int32_t base){return win__strtoui64(text,end,base);}
extern "C" int32_t win_rand(void){return std::rand()&0x7fff;}
extern "C" int32_t win_rand_s(uint32_t* value) {
    if(!value)return 22;   // EINVAL
    return win_BCryptGenRandom(nullptr,reinterpret_cast<uint8_t*>(value),4,2)>=0?0:22;   // BCRYPT_USE_SYSTEM_PREFERRED_RNG
}
extern "C" void* win_bsearch(const void* key,const void* base,uint64_t count,uint64_t size,const void* compare) {
    auto p=static_cast<const uint8_t*>(base);
    uint64_t low=0,high=count;
    while(low<high) {
        uint64_t mid=(low+high)/2;
        int32_t c=guestCallCompare(compare,key,p+mid*size);
        if(!c)return const_cast<uint8_t*>(p+mid*size);
        if(c<0)high=mid;else low=mid+1;
    }
    return nullptr;
}
// Time: UTC, no daylight saving (the console's clock is what time() gives).
extern "C" int32_t* win___daylight(void){return &windowsDaylight;}
extern "C" int32_t* win___timezone(void){return &timezoneSeconds;}
extern "C" char** win___tzname(void){return tzNames;}
extern "C" void win__tzset(void){}
extern "C" int32_t win_clock(void) {
    static const auto start=std::chrono::steady_clock::now();
    return int32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());   // CLOCKS_PER_SEC 1000
}
extern "C" int32_t win__gmtime64_s(void* out,const int64_t* time) {
    if(!out||!time)return 22;
    std::time_t t=std::time_t(*time);std::tm result{};
    if(!gmtime_r(&t,&result))return 22;
    toWindowsTm(result,out);return 0;
}
extern "C" int32_t win__localtime64_s(void* out,const int64_t* time){return win__gmtime64_s(out,time);}
extern "C" int64_t win__mktime64(void* windowsTm) {
    if(!windowsTm)return -1;
    std::tm t=fromWindowsTm(windowsTm);
    std::time_t result=timegm(&t);
    toWindowsTm(t,windowsTm);
    return int64_t(result);
}

// ---- The Visual C++ 2015+ runtime and the game's ucrtbase (title 1.55) -------
// vcruntime140, msvcp140 and concrt140 (the engine's data\bin) import these
// from the api-ms-win-crt-* sets, and Forza Horizon 3 from ucrtbase.dll.
// The "C" locale only. Where the UCRT would call the invalid-parameter
// handler, the secure (_s) functions return the error code to the caller.
namespace {
constexpr int32_t Einval=22,Erange=34,Struncate=80;
constexpr uint64_t Truncate=~0ull;   // _TRUNCATE
void* newHandler=nullptr;
void* invalidParameterHandler=nullptr;
int32_t commitMode=0;
std::recursive_mutex localeLock;
// The UCRT's printf option: a wide printf's %s and %c take wide strings
// (Visual C++'s default, _CRT_INTERNAL_PRINTF_LEGACY_WIDE_SPECIFIERS).
constexpr uint64_t LegacyWideSpecifiers=4;
// A wide format as format() reads it: %s and %c become %ls/%lc where they
// take wide strings and %hs/%hc where narrow; %S/%C are the other width.
std::string narrowFormat(const uint16_t* text,uint64_t options) {
    std::string in=utf8(text,length(text)),out;
    bool wideDefault=(options&LegacyWideSpecifiers)!=0;
    for(size_t n=0;n<in.size();++n) {
        out+=in[n];
        if(in[n]!='%')continue;
        size_t m=n+1;
        if(m<in.size()&&in[m]=='%'){out+='%';n=m;continue;}
        bool sized=false;
        while(m<in.size()&&std::strchr("-+ #0'.*0123456789",in[m]))out+=in[m++];
        while(m<in.size()&&std::strchr("hlwLIjzt",in[m])){sized=true;out+=in[m++];}
        if(m<in.size()&&!sized) {
            char c=in[m];
            if(c=='s'||c=='c')out+=wideDefault?"l":"h";
            else if(c=='S'||c=='C'){out+=wideDefault?"h":"l";in[m]=char(c+32);}
        }
        n=m-1;
    }
    return out;
}
std::u16string wideOutput(const uint16_t* text,uint64_t options,const void* arguments) {
    return utf16(format(narrowFormat(text,options).c_str(),static_cast<const uint64_t*>(arguments)));
}
// The first n characters of text into buffer, terminated.
template<typename Char> void putText(Char* buffer,const Char* text,size_t n) {
    std::memcpy(buffer,text,n*sizeof(Char));buffer[n]=0;
}
// _vsnprintf_s and _vsnwprintf_s: at most maxCount characters; with
// _TRUNCATE as much as fits. -1 when cut, and an empty buffer when the
// characters asked for do not fit.
template<typename Char> int32_t boundedOutput(Char* buffer,uint64_t count,uint64_t maxCount,const Char* out,size_t size) {
    size_t want=std::min<uint64_t>(size,maxCount);
    if(want>=count) {
        if(maxCount!=Truncate){buffer[0]=0;return -1;}
        putText(buffer,out,size_t(count-1));return -1;
    }
    putText(buffer,out,want);
    return want<size?-1:int32_t(size);
}
uint16_t lowerWide(uint16_t c){return c>='A'&&c<='Z'?uint16_t(c+32):c;}
int32_t lowerByte(int32_t c){return c>='A'&&c<='Z'?c+32:c;}
// The "C" locale's character table, as __pctype_func gives it (entry -1 is EOF).
struct CtypeTable {
    uint16_t entries[257]{};
    CtypeTable() {
        for(int c=0;c<0x80;++c) {
            uint16_t bits=0;
            if(std::isupper(c))bits|=0x101;
            if(std::islower(c))bits|=0x102;
            if(std::isdigit(c))bits|=0x4;
            if(std::isspace(c))bits|=0x8;
            if(std::ispunct(c))bits|=0x10;
            if(std::iscntrl(c))bits|=0x20;
            if(c==' '||c=='\t')bits|=0x40;
            if(std::isxdigit(c))bits|=0x80;
            entries[c+1]=bits;
        }
    }
};
const CtypeTable ctypeTable;
uint16_t ctypeBits(int32_t c){return c>=-1&&c<256?ctypeTable.entries[c+1]:0;}
// FP_INFINITE 1, FP_NAN 2, FP_NORMAL -1, FP_SUBNORMAL -2, FP_ZERO 0: Windows' values.
template<typename Real> int16_t fpClass(Real x) {
    switch(std::fpclassify(x)) {
        case FP_INFINITE:return 1;
        case FP_NAN:return 2;
        case FP_NORMAL:return -1;
        case FP_SUBNORMAL:return -2;
        default:return 0;
    }
}
// An integer as text in a radix (the _itoa family).
template<typename Char> int32_t integerText(uint64_t magnitude,bool negative,Char* text,uint64_t size,int32_t radix) {
    if(!text||!size)return Einval;
    text[0]=0;
    if(radix<2||radix>36)return Einval;
    char digits[72];size_t n=0;
    do{auto d=magnitude%uint64_t(radix);digits[n++]=char(d<10?'0'+d:'a'+d-10);magnitude/=uint64_t(radix);}while(magnitude);
    if(negative)digits[n++]='-';
    if(n+1>size)return Erange;
    for(size_t k=0;k<n;++k)text[k]=Char(digits[n-1-k]);
    text[n]=0;
    return 0;
}
template<typename Char> size_t textLength(const Char* text,uint64_t limit) {
    size_t n=0;while(n<limit&&text[n])++n;return n;
}
// strcpy_s, strcat_s and strncpy_s (count Truncate cuts at the buffer).
template<typename Char> int32_t copySecure(Char* to,uint64_t size,const Char* from,uint64_t count,bool append) {
    if(!to||!size)return Einval;
    if(!from){to[0]=0;return Einval;}
    size_t start=append?textLength(to,size):0;
    if(start==size){to[0]=0;return Einval;}
    size_t n=textLength(from,count);
    if(start+n+1>size) {
        if(count==Truncate){putText(to+start,from,size_t(size-start-1));return Struncate;}
        to[0]=0;return Erange;
    }
    putText(to+start,from,n);
    return 0;
}
constexpr uint64_t Unlimited=Truncate-1;
// wcsto* through the narrow conversions; the end moves by as many
// characters (the characters that make a number are ASCII).
template<typename Value,typename Convert> Value wideNumber(const uint16_t* text,uint16_t** end,Convert convert) {
    if(!text){if(end)*end=nullptr;return Value(0);}
    std::string ascii;
    for(size_t n=0;text[n]&&text[n]<0x80;++n)ascii+=char(text[n]);
    char* stop=nullptr;Value value=convert(ascii.c_str(),&stop);
    if(end)*end=const_cast<uint16_t*>(text)+(stop-ascii.c_str());
    return value;
}
// _get_stream_buffer_pointers: msvcp140's filebuf reads a FILE's buffer
// through these. The host's FILE is opaque, so the buffer is always empty
// and every character goes through fgetc and fputc.
struct StreamBuffer {char* base=nullptr;char* pointer=nullptr;int32_t count=0;};
std::mutex streamBuffersLock;
std::unordered_map<void*,std::unique_ptr<StreamBuffer>> streamBuffers;
// The "C" locale's time names.
const char* const dayAbbr[7]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
const char* const dayName[7]={"Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday"};
const char* const monthAbbr[12]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
const char* const monthName[12]={"January","February","March","April","May","June","July","August","September","October","November","December"};
// _Getdays' form: ":Sun:Sunday:Mon:Monday...".
std::string joined(const char* const* abbr,const char* const* full,int count) {
    std::string text;
    for(int n=0;n<count;++n){text+=':';text+=abbr[n];text+=':';text+=full[n];}
    return text;
}
// A malloc'd copy (msvcp140 frees it with free).
template<typename Char> Char* heapText(const std::string& text) {
    auto block=static_cast<Char*>(azimuth::heapAlloc((text.size()+1)*sizeof(Char),16,false));
    if(!block)return nullptr;
    for(size_t n=0;n<=text.size();++n)block[n]=Char(uint8_t(text.c_str()[n]));
    return block;
}
// struct __crt_lc_time_data: 43 narrow strings, the calendar type and a
// reference count, the same 43 strings wide and the locale name. One block
// with the strings after the fields, which msvcp140 frees with free.
void* timeNames() {
    std::vector<std::string> strings;
    for(auto s:dayAbbr)strings.push_back(s);
    for(auto s:dayName)strings.push_back(s);
    for(auto s:monthAbbr)strings.push_back(s);
    for(auto s:monthName)strings.push_back(s);
    for(auto s:{"AM","PM","MM/dd/yy","dddd, MMMM dd, yyyy","HH:mm:ss"})strings.push_back(s);
    constexpr size_t NarrowFields=43*8,Header=NarrowFields+8+44*8;
    size_t total=Header+4;
    for(auto& s:strings)total+=(s.size()+1)*3;
    auto block=static_cast<uint8_t*>(azimuth::heapAlloc(total,16,true));
    if(!block)return nullptr;
    int32_t calendar=1;std::memcpy(block+NarrowFields,&calendar,4);
    auto at=block+Header;
    for(size_t n=0;n<strings.size();++n) {
        auto& s=strings[n];auto field=reinterpret_cast<char*>(at);
        std::memcpy(at,s.c_str(),s.size()+1);at+=s.size()+1;
        std::memcpy(block+n*8,&field,8);
    }
    if((at-block)&1)++at;
    for(size_t n=0;n<=strings.size();++n) {
        auto field=reinterpret_cast<uint16_t*>(at);
        std::string s=n<strings.size()?strings[n]:std::string();   // the last: the locale name, empty
        for(size_t k=0;k<=s.size();++k){uint16_t c=uint8_t(s.c_str()[k]);std::memcpy(at,&c,2);at+=2;}
        std::memcpy(block+NarrowFields+8+n*8,&field,8);
    }
    return block;
}
// _splitpath's parts: drive "X:", directory up to the last slash, name,
// extension from the last dot.
struct PathParts {std::string drive,dir,name,ext;};
PathParts splitPath(const char* path) {
    PathParts parts;std::string p=path?path:"";
    if(p.size()>=2&&p[1]==':'){parts.drive=p.substr(0,2);p=p.substr(2);}
    auto slash=p.find_last_of("\\/");
    if(slash!=std::string::npos){parts.dir=p.substr(0,slash+1);p=p.substr(slash+1);}
    auto dot=p.find_last_of('.');
    if(dot!=std::string::npos){parts.ext=p.substr(dot);p=p.substr(0,dot);}
    parts.name=p;
    return parts;
}
std::string madePath(const char* drive,const char* dir,const char* name,const char* ext) {
    std::string path;
    if(drive&&*drive){path+=drive[0];path+=':';}
    if(dir&&*dir){path+=dir;if(path.back()!='\\'&&path.back()!='/')path+='\\';}
    if(name)path+=name;
    if(ext&&*ext){if(*ext!='.')path+='.';path+=ext;}
    return path;
}
// A failed Win32 call as errno, for the CRT's file functions.
int32_t fromWin32(int32_t ok) {
    if(ok)return 0;
    auto e=win_GetLastError();
    lastErrno=e==2||e==3?ENOENT:e==5?EACCES:e==80||e==183?EEXIST:e==145?ENOTEMPTY:EINVAL;
    return -1;
}
}

// Startup and process end.
// _PIFV initializers: the first that fails ends the table with its result.
extern "C" int32_t win__initterm_e(void* const* first,void* const* last) {
    for(;first<last;++first)
        if(*first)if(auto result=int32_t(guestCall8(*first,0,0,0,0,0,0,0,0)))return result;
    return 0;
}
// The engine's process ends only when the console closes the title, so the
// CRT's end has nothing to run (_crt_atexit's table is never run either).
extern "C" void win__cexit(void){}
extern "C" void win__c_exit(void){}
extern "C" void win_exit(int32_t code){stopGuest("exit("+std::to_string(code)+") chamado pelo jogo ou por uma DLL carregada");}
extern "C" void win_terminate(void){stopGuest("terminate(): excecao C++ sem tratamento no jogo ou numa DLL carregada");}
// Exceptions the CRT does not turn into signals go on to the next handler.
extern "C" int32_t win__seh_filter_dll(uint32_t,void*){return 0;}   // EXCEPTION_CONTINUE_SEARCH
extern "C" int32_t win__seh_filter_exe(uint32_t,void*){return 0;}
extern "C" void* win__set_new_handler(void* handler) {
    std::lock_guard<std::recursive_mutex> guard(localeLock);
    auto old=newHandler;newHandler=handler;return old;
}
// The new handler (int(size_t)) frees memory and asks for another try, or gives up.
extern "C" int32_t win__callnewh(uint64_t size) {
    void* handler;{std::lock_guard<std::recursive_mutex> guard(localeLock);handler=newHandler;}
    if(!handler)return 0;
    return int32_t(guestCall8(handler,size,0,0,0,0,0,0,0))?1:0;
}
extern "C" void win__endthreadex(uint32_t code){win_ExitThread(code);}
extern "C" void* win__set_invalid_parameter_handler(void* handler) {
    std::lock_guard<std::recursive_mutex> guard(localeLock);
    auto old=invalidParameterHandler;invalidParameterHandler=handler;return old;
}
// A registered handler (expression, function, file, line, reserved) runs and
// the caller goes on, as on Windows; with none, Windows ends the process.
extern "C" void win__invalid_parameter_noinfo(void) {
    void* handler;{std::lock_guard<std::recursive_mutex> guard(localeLock);handler=invalidParameterHandler;}
    if(!handler)stopGuest("CRT: parametro invalido (_invalid_parameter_noinfo) sem tratador registrado");
    log("CRT: parametro invalido; tratador registrado chamado ("+codeCallers()+")");
    guestCall8(handler,0,0,0,0,0,0,0,0);
}
extern "C" void win__invalid_parameter_noinfo_noreturn(void) {
    stopGuest("CRT: parametro invalido (_invalid_parameter_noinfo_noreturn); o Windows encerraria o processo");
}
extern "C" int32_t win__configthreadlocale(int32_t){return 2;}   // _DISABLE_PER_THREAD_LOCALE
extern "C" int32_t* win___p__commode(void){return &commitMode;}
extern "C" int32_t win__set_fmode(int32_t mode){return mode==0x4000||mode==0x8000?0:Einval;}   // _O_TEXT, _O_BINARY
extern "C" void win___setusermatherr(void*){}
extern "C" void win__set_app_type(int32_t){}
extern "C" char* win__get_narrow_winmain_command_line(void){static char empty[]="";return empty;}
// Thread-local destructors run at exit, which never comes (see _cexit).
extern "C" void win__register_thread_local_exe_atexit_callback(void*){}

// Locale.
extern "C" const uint16_t* win___pctype_func(void){return ctypeTable.entries+1;}
extern "C" int32_t win__isctype_l(int32_t c,int32_t mask,void*){return ctypeBits(c)&mask;}
// LC_ALL to LC_TIME: no names, the "C" locale's.
extern "C" uint16_t** win____lc_locale_name_func(void){static uint16_t* names[6]={};return names;}
extern "C" uint32_t win____lc_collate_cp_func(void){return 0;}
extern "C" void win__lock_locales(void){localeLock.lock();}
extern "C" void win__unlock_locales(void){localeLock.unlock();}
extern "C" uint16_t* win__wsetlocale(int32_t,const uint16_t* locale) {
    static uint16_t c[]={'C',0};
    if(locale&&*locale&&!(locale[0]=='C'&&!locale[1]))log("CRT: _wsetlocale(\""+utf8(locale,length(locale))+"\") fica no locale \"C\"");
    return c;
}
// _locale_t: __crt_locale_pointers' two pointers, both null (the "C" locale).
// The *_l functions ignore it.
extern "C" void* win__create_locale(int32_t,const char* name) {
    if(name&&*name&&std::strcmp(name,"C"))log(std::string("CRT: _create_locale(\"")+name+"\") atendido com o locale \"C\"");
    return azimuth::heapAlloc(16,16,true);
}
extern "C" void win__free_locale(void* locale){if(locale)azimuth::heapFree(locale);}

// Characters and strings.
extern "C" int32_t win_isupper(int32_t c){return ctypeBits(c)&0x1;}
extern "C" int32_t win_islower(int32_t c){return ctypeBits(c)&0x2;}
extern "C" int32_t win_isdigit(int32_t c){return ctypeBits(c)&0x4;}
extern "C" int32_t win_toupper(int32_t c){return c>='a'&&c<='z'?c-32:c;}
extern "C" int32_t win_iswascii(uint16_t c){return c<0x80;}
extern "C" int32_t win_iswspace(uint16_t c){return (c>=9&&c<=13)||c==' '||c==0x85||c==0xa0||c==0x1680||(c>=0x2000&&c<=0x200a)||c==0x2028||c==0x2029||c==0x202f||c==0x205f||c==0x3000;}
extern "C" int32_t win_strcpy_s(char* to,uint64_t size,const char* from){return copySecure(to,size,from,Unlimited,false);}
extern "C" int32_t win_strcat_s(char* to,uint64_t size,const char* from){return copySecure(to,size,from,Unlimited,true);}
extern "C" int32_t win_strncpy_s(char* to,uint64_t size,const char* from,uint64_t count) {
    if(!count&&to&&size){to[0]=0;return 0;}
    return copySecure(to,size,from,count,false);
}
extern "C" int32_t win_wcscpy_s(uint16_t* to,uint64_t size,const uint16_t* from){return copySecure(to,size,from,Unlimited,false);}
extern "C" int32_t win_wcscat_s(uint16_t* to,uint64_t size,const uint16_t* from){return copySecure(to,size,from,Unlimited,true);}
extern "C" const uint16_t* win_wcschr(const uint16_t* text,uint16_t c) {
    while(*text&&*text!=c)++text;
    return *text==c?text:nullptr;
}
extern "C" int32_t win_wcscmp(const uint16_t* a,const uint16_t* b) {
    while(*a&&*a==*b){++a;++b;}
    return int32_t(*a)-int32_t(*b);
}
extern "C" uint16_t* win_wcsncpy(uint16_t* to,const uint16_t* from,uint64_t count) {
    for(uint64_t i=0;i<count;++i) {
        to[i]=*from;
        if(*from)++from;
    }
    return to;
}
extern "C" int32_t win_wcsncpy_s(uint16_t* to,uint64_t size,const uint16_t* from,uint64_t count) {
    if(!count&&to&&size){to[0]=0;return 0;}
    return copySecure(to,size,from,count,false);
}
extern "C" uint64_t win_strnlen(const char* text,uint64_t limit){return text?textLength(text,limit):0;}
extern "C" uint64_t win_wcsnlen(const uint16_t* text,uint64_t limit){return text?textLength(text,limit):0;}
extern "C" uint64_t win___strncnt(const char* text,uint64_t limit){return text?textLength(text,limit):0;}
extern "C" uint16_t* win__wcsdup(const uint16_t* text) {
    if(!text)return nullptr;
    size_t n=length(text);
    auto copy=static_cast<uint16_t*>(azimuth::heapAlloc((n+1)*2,16,false));
    if(!copy){lastErrno=ENOMEM;return nullptr;}
    putText(copy,text,n);return copy;
}
extern "C" int32_t win__strnicmp(const char* a,const char* b,uint64_t count) {
    for(uint64_t n=0;n<count;++n) {
        int32_t x=lowerByte(uint8_t(a[n])),y=lowerByte(uint8_t(b[n]));
        if(x!=y)return x-y;
        if(!x)return 0;
    }
    return 0;
}
extern "C" int32_t win__stricmp(const char* a,const char* b){return win__strnicmp(a,b,Truncate);}
extern "C" int32_t win_lstrcmpiA(const char* a,const char* b){return win__stricmp(a,b);}
extern "C" char* win__strdup(const char* text) {
    if(!text)return nullptr;
    auto size=std::strlen(text)+1;
    auto copy=static_cast<char*>(win_malloc(size));
    if(copy)std::memcpy(copy,text,size);
    return copy;
}
extern "C" int64_t win_atoll(const char* text){return win__strtoi64(text,nullptr,10);}
extern "C" void* win__localtime64(const int64_t* time) {
    thread_local int32_t result[9];
    return win__localtime64_s(result,time)?nullptr:result;
}
extern "C" uint64_t win__strftime_l(char* out,uint64_t size,const char* format,const void* time,void*) {
    auto tm=fromWindowsTm(time);
    return std::strftime(out,size,format,&tm);
}
extern "C" int32_t win_strerror_s(char* out,uint64_t size,int32_t error) {
    if(!out||!size)return lastErrno=EINVAL;
    std::snprintf(out,size,"%s",win_strerror(error));
    return 0;
}
extern "C" int32_t win__wcsnicmp(const uint16_t* a,const uint16_t* b,uint64_t count) {
    for(uint64_t n=0;n<count;++n) {
        int32_t x=lowerWide(a[n]),y=lowerWide(b[n]);
        if(x!=y)return x-y;
        if(!x)return 0;
    }
    return 0;
}
extern "C" int32_t win__wcsicmp(const uint16_t* a,const uint16_t* b){return win__wcsnicmp(a,b,Truncate);}
extern "C" int32_t win_wcsncmp(const uint16_t* a,const uint16_t* b,uint64_t count) {
    for(uint64_t n=0;n<count;++n) {
        if(a[n]!=b[n])return a[n]<b[n]?-1:1;
        if(!a[n])return 0;
    }
    return 0;
}
extern "C" uint16_t* win_wcstok_s(uint16_t* text,const uint16_t* delimiters,uint16_t** context) {
    if(!context||!delimiters||(!text&&!*context)){lastErrno=Einval;return nullptr;}
    auto p=text?text:*context;
    auto isDelimiter=[&](uint16_t c){for(auto d=delimiters;*d;++d)if(*d==c)return true;return false;};
    while(*p&&isDelimiter(*p))++p;
    if(!*p){*context=p;return nullptr;}
    auto token=p;
    while(*p&&!isDelimiter(*p))++p;
    if(*p)*p++=0;
    *context=p;
    return token;
}
// Wide to the "C" locale's bytes: above 0x7f nothing converts (EILSEQ).
extern "C" int32_t win_wcstombs_s(uint64_t* converted,char* to,uint64_t size,const uint16_t* from,uint64_t count) {
    if(converted)*converted=0;
    if(!from||(to&&!size)){if(to&&size)to[0]=0;return Einval;}
    size_t n=0;
    for(;from[n]&&(count==Truncate||n<count);++n) {
        if(from[n]>0x7f){if(to)to[0]=0;return 42;}   // EILSEQ
        if(to) {
            if(n+1>=size) {
                if(count==Truncate){to[n]=0;if(converted)*converted=n+1;return Struncate;}
                to[0]=0;return Erange;
            }
            to[n]=char(from[n]);
        }
    }
    if(to)to[n]=0;
    if(converted)*converted=n+1;
    return 0;
}

// Number conversions.
extern "C" int32_t win_atoi(const char* text){return text?int32_t(std::strtol(text,nullptr,10)):0;}
extern "C" int32_t win_atol(const char* text){return win_atoi(text);}
extern "C" int64_t win__atoi64(const char* text){return text?int64_t(std::strtoll(text,nullptr,10)):0;}
extern "C" double win_atof(const char* text){return text?std::strtod(text,nullptr):0;}
extern "C" int32_t win_wcstol(const uint16_t* text,uint16_t** end,int32_t base) {
    return wideNumber<int32_t>(text,end,[&](const char* t,char** e){return win_strtol(t,e,base);});
}
extern "C" uint32_t win_wcstoul(const uint16_t* text,uint16_t** end,int32_t base) {
    return wideNumber<uint32_t>(text,end,[&](const char* t,char** e){return win_strtoul(t,e,base);});
}
extern "C" uint64_t win__wcstoui64(const uint16_t* text,uint16_t** end,int32_t base) {
    return wideNumber<uint64_t>(text,end,[&](const char* t,char** e){return win__strtoui64(t,e,base);});
}
extern "C" double win_wcstod(const uint16_t* text,uint16_t** end) {
    return wideNumber<double>(text,end,[](const char* t,char** e){return win_strtod(t,e);});
}
extern "C" float win_strtof(const char* text,char** end){errno=0;float v=std::strtof(text,end);if(errno)lastErrno=errno;return v;}
extern "C" float win_wcstof(const uint16_t* text,uint16_t** end) {
    return wideNumber<float>(text,end,[](const char* t,char** e){return win_strtof(t,e);});
}
extern "C" int32_t win__wtoi(const uint16_t* text){return win_wcstol(text,nullptr,10);}
extern "C" int32_t win__wtol(const uint16_t* text){return win_wcstol(text,nullptr,10);}
extern "C" double win__strtod_l(const char* text,char** end,void*){return win_strtod(text,end);}
extern "C" double win__wcstod_l(const uint16_t* text,uint16_t** end,void*){return win_wcstod(text,end);}
extern "C" int64_t win__strtoi64_l(const char* text,char** end,int32_t base,void*){return win__strtoi64(text,end,base);}
extern "C" uint64_t win__strtoui64_l(const char* text,char** end,int32_t base,void*){return win__strtoui64(text,end,base);}
// Base 10 is signed; other radixes print the 32-bit pattern.
extern "C" int32_t win__itoa_s(int32_t value,char* text,uint64_t size,int32_t radix) {
    bool negative=radix==10&&value<0;
    return integerText(negative?uint64_t(-int64_t(value)):uint64_t(uint32_t(value)),negative,text,size,radix);
}
extern "C" char* win__itoa(int32_t value,char* text,int32_t radix){win__itoa_s(value,text,34,radix);return text;}
extern "C" int32_t win__itow_s(int32_t value,uint16_t* text,uint64_t size,int32_t radix) {
    bool negative=radix==10&&value<0;
    return integerText(negative?uint64_t(-int64_t(value)):uint64_t(uint32_t(value)),negative,text,size,radix);
}
extern "C" int32_t win__i64toa_s(int64_t value,char* text,uint64_t size,int32_t radix) {
    bool negative=radix==10&&value<0;
    return integerText(negative?0-uint64_t(value):uint64_t(value),negative,text,size,radix);
}
extern "C" int32_t win__ui64toa_s(uint64_t value,char* text,uint64_t size,int32_t radix){return integerText(value,false,text,size,radix);}
extern "C" int32_t win__i64tow_s(int64_t value,uint16_t* text,uint64_t size,int32_t radix) {
    bool negative=radix==10&&value<0;
    return integerText(negative?0-uint64_t(value):uint64_t(value),negative,text,size,radix);
}
extern "C" int32_t win__ui64tow_s(uint64_t value,uint16_t* text,uint64_t size,int32_t radix){return integerText(value,false,text,size,radix);}
// ldiv_t is 8 bytes and comes back in rax: the quotient low, the remainder high.
extern "C" uint64_t win_ldiv(int32_t numerator,int32_t denominator) {
    if(!denominator)stopGuest("ldiv: divisao por zero");
    int32_t quotient=numerator/denominator,remainder=numerator%denominator;
    return uint64_t(uint32_t(quotient))|(uint64_t(uint32_t(remainder))<<32);
}
extern "C" void win__splitpath(const char* path,char* drive,char* dir,char* name,char* ext) {
    auto parts=splitPath(path);
    if(drive)std::strcpy(drive,parts.drive.c_str());
    if(dir)std::strcpy(dir,parts.dir.c_str());
    if(name)std::strcpy(name,parts.name.c_str());
    if(ext)std::strcpy(ext,parts.ext.c_str());
}
extern "C" int32_t win__splitpath_s(const char* path,char* drive,uint64_t driveSize,char* dir,uint64_t dirSize,char* name,uint64_t nameSize,char* ext,uint64_t extSize) {
    if(!path)return Einval;
    auto parts=splitPath(path);
    struct Field {char* to;uint64_t size;const std::string* text;};
    Field fields[4]={{drive,driveSize,&parts.drive},{dir,dirSize,&parts.dir},{name,nameSize,&parts.name},{ext,extSize,&parts.ext}};
    for(auto& f:fields)
        if(f.to&&f.text->size()+1>f.size){for(auto& g:fields)if(g.to&&g.size)g.to[0]=0;return Erange;}
    for(auto& f:fields)if(f.to)std::memcpy(f.to,f.text->c_str(),f.text->size()+1);
    return 0;
}
extern "C" void win__makepath(char* path,const char* drive,const char* dir,const char* name,const char* ext) {
    if(path)std::strcpy(path,madePath(drive,dir,name,ext).c_str());
}
extern "C" int32_t win__makepath_s(char* path,uint64_t size,const char* drive,const char* dir,const char* name,const char* ext) {
    if(!path||!size)return Einval;
    auto made=madePath(drive,dir,name,ext);
    if(made.size()+1>size){path[0]=0;return Erange;}
    std::memcpy(path,made.c_str(),made.size()+1);return 0;
}

// Math.
extern "C" float win_expf(float x){return std::exp(x);}
extern "C" float win_logf(float x){return std::log(x);}
extern "C" float win_log10f(float x){return std::log10(x);}
extern "C" float win_log2f(float x){return std::log2(x);}
extern "C" float win_cosf(float x){return std::cos(x);}
extern "C" float win_tanf(float x){return std::tan(x);}
extern "C" float win_acosf(float x){return std::acos(x);}
extern "C" float win_asinf(float x){return std::asin(x);}
extern "C" float win_atanf(float x){return std::atan(x);}
extern "C" float win_tanhf(float x){return std::tanh(x);}
extern "C" float win_atan2f(float y,float x){return std::atan2(y,x);}
extern "C" float win_powf(float x,float y){return std::pow(x,y);}
extern "C" float win_fmodf(float x,float y){return std::fmod(x,y);}
extern "C" float win_fmaxf(float x,float y){return std::fmax(x,y);}
extern "C" float win_lgammaf(float x){return std::lgamma(x);}
extern "C" double win_log2(double x){return std::log2(x);}
extern "C" double win_lgamma(double x){return std::lgamma(x);}
extern "C" double win_lgammal(double x){return std::lgamma(x);}   // long double is a double on Windows
extern "C" double win_fmod(double x,double y){return std::fmod(x,y);}
extern "C" double win_fmin(double x,double y){return std::fmin(x,y);}
extern "C" double win_copysign(double x,double y){return std::copysign(x,y);}
extern "C" double win_ldexp(double x,int32_t exponent){return std::ldexp(x,exponent);}
extern "C" int32_t win__finite(double x){return std::isfinite(x);}
extern "C" int32_t win__finitef(float x){return std::isfinite(x);}
extern "C" int32_t win__isnan(double x){return std::isnan(x);}
extern "C" int32_t win__isnanf(float x){return std::isnan(x);}
extern "C" int16_t win__dclass(double x){return fpClass(x);}
extern "C" int16_t win__fdclass(float x){return fpClass(x);}
extern "C" int16_t win__fdtest(float* x){return x?fpClass(*x):0;}
extern "C" int32_t win__dsign(double x){return std::signbit(x)?0x8000:0;}
extern "C" int32_t win__fdsign(float x){return std::signbit(x)?0x8000:0;}
extern "C" void win_srand(uint32_t seed){std::srand(seed);}   // rand is std::rand's
extern "C" int64_t win__time64(int64_t* out){int64_t now=int64_t(std::time(nullptr));if(out)*out=now;return now;}

// Streams.
extern "C" int32_t win_fgetc(void* file){return win_getc(file);}
extern "C" uint16_t win_fgetwc(void* file){return win_getwc(file);}
// Sharing modes mean nothing to the host's files.
extern "C" void* win__fsopen(const char* path,const char* mode,int32_t){return win_fopen(path,mode);}
extern "C" void* win__wfsopen(const uint16_t* path,const uint16_t* mode,int32_t){return win__wfopen(path,mode);}
extern "C" int32_t win_fopen_s(void** file,const char* path,const char* mode) {
    if(!file)return Einval;
    *file=nullptr;
    if(!path||!mode)return Einval;
    lastErrno=0;
    *file=win_fopen(path,mode);
    return *file?0:(lastErrno?lastErrno:ENOENT);
}
extern "C" int32_t win__fseeki64(void* file,int64_t offset,int32_t origin) {
    return logStream(file)?-1:fseeko(hostFile(file),off_t(offset),origin);
}
extern "C" int32_t win__get_stream_buffer_pointers(void* file,char*** base,char*** pointer,int32_t** count) {
    if(!file)return Einval;
    std::lock_guard<std::mutex> guard(streamBuffersLock);
    auto& buffer=streamBuffers[file];
    if(!buffer)buffer=std::make_unique<StreamBuffer>();
    if(base)*base=&buffer->base;
    if(pointer)*pointer=&buffer->pointer;
    if(count)*count=&buffer->count;
    return 0;
}
// stdout and stderr go to the log a line at a time, under their own lock.
extern "C" void win__lock_file(void* file){if(file&&!logStream(file))flockfile(hostFile(file));}
extern "C" void win__unlock_file(void* file){if(file&&!logStream(file))funlockfile(hostFile(file));}
// sprintf_s: the whole text, or an empty buffer and -1.
extern "C" int32_t win___stdio_common_vsprintf_s(uint64_t,char* buffer,uint64_t count,const char* text,void*,const void* arguments) {
    return win_vsprintf_s(buffer,count,text,arguments);
}
// Legacy MSVCRT can fill the entire buffer without a trailing NUL.
template<class Char,class String>
static int32_t legacyOutput(Char* buffer,uint64_t count,const String& out) {
    if(!buffer)return int32_t(out.size());
    auto copied=std::min<size_t>(count,out.size());
    std::memcpy(buffer,out.data(),copied*sizeof(Char));
    if(copied<count)buffer[copied]=0;
    return copied<out.size()?-1:int32_t(copied);
}
extern "C" int32_t win__vsnprintf(char* buffer,uint64_t count,const char* text,const void* arguments) {
    return legacyOutput(buffer,count,format(text,static_cast<const uint64_t*>(arguments)));
}
extern "C" int32_t win__vsnwprintf(uint16_t* buffer,uint64_t count,const uint16_t* text,const void* arguments) {
    return legacyOutput(buffer,count,wideOutput(text,LegacyWideSpecifiers,arguments));
}
extern "C" int32_t win___stdio_common_vsnprintf_s(uint64_t,char* buffer,uint64_t count,uint64_t maxCount,const char* text,void*,const void* arguments) {
    if(!buffer||!count||!text){if(buffer&&count)buffer[0]=0;return -1;}
    auto out=format(text,static_cast<const uint64_t*>(arguments));
    return boundedOutput(buffer,count,maxCount,out.data(),out.size());
}
// swprintf: with no buffer, the length; cut, -1 (as __stdio_common_vsprintf).
extern "C" int32_t win___stdio_common_vswprintf(uint64_t options,uint16_t* buffer,uint64_t count,const uint16_t* text,void*,const void* arguments) {
    if(!text)return -1;
    auto out=wideOutput(text,options,arguments);
    auto chars=reinterpret_cast<const uint16_t*>(out.data());
    if(!buffer||!count)return int32_t(out.size());
    if(out.size()<count){putText(buffer,chars,out.size());return int32_t(out.size());}
    putText(buffer,chars,size_t(count-1));
    return options&StandardSnprintf?int32_t(out.size()):-1;
}
extern "C" int32_t win___stdio_common_vswprintf_s(uint64_t options,uint16_t* buffer,uint64_t count,const uint16_t* text,void*,const void* arguments) {
    if(!buffer||!count||!text){if(buffer&&count)buffer[0]=0;return -1;}
    auto out=wideOutput(text,options,arguments);
    if(out.size()+1>count){buffer[0]=0;return -1;}
    putText(buffer,reinterpret_cast<const uint16_t*>(out.data()),out.size());return int32_t(out.size());
}
extern "C" int32_t win___stdio_common_vsnwprintf_s(uint64_t options,uint16_t* buffer,uint64_t count,uint64_t maxCount,const uint16_t* text,void*,const void* arguments) {
    if(!buffer||!count||!text){if(buffer&&count)buffer[0]=0;return -1;}
    auto out=wideOutput(text,options,arguments);
    return boundedOutput(buffer,count,maxCount,reinterpret_cast<const uint16_t*>(out.data()),out.size());
}
// swscanf: input and format as UTF-8 through the narrow scanner. The text
// conversions that store wide characters (%s %c %[ by the width rules, as
// in narrowFormat) are read into the host's buffers and copied as UTF-16.
extern "C" int32_t win___stdio_common_vswscanf(uint64_t options,const uint16_t* input,uint64_t count,const uint16_t* text,void* locale,const void* arguments) {
    if(!input||!text)return -1;
    auto source=utf8(input,count==Truncate?length(input):textLength(input,count));
    std::string fmt=utf8(text,length(text)),plain;
    bool wideDefault=(options&LegacyWideSpecifiers)!=0;
    std::vector<bool> wideTargets;   // per argument slot
    for(size_t n=0;n<fmt.size();++n) {
        plain+=fmt[n];
        if(fmt[n]!='%')continue;
        size_t m=n+1;
        if(m<fmt.size()&&fmt[m]=='%'){plain+='%';n=m;continue;}
        bool skip=m<fmt.size()&&fmt[m]=='*';
        while(m<fmt.size()&&(fmt[m]=='*'||std::isdigit(uint8_t(fmt[m]))))plain+=fmt[m++];
        int width=0;   // 1 narrow (h), 2 wide (l, w)
        while(m<fmt.size()&&std::strchr("hlwLIjzt",fmt[m])) {
            if(fmt[m]=='h')width=1;else if(fmt[m]=='l'||fmt[m]=='w')width=2;
            plain+=fmt[m++];
        }
        if(m>=fmt.size())break;
        char c=fmt[m];
        bool textual=c=='s'||c=='c'||c=='['||c=='S'||c=='C';
        if(textual) {
            if(width)plain.resize(plain.size()-1);   // the narrow scanner reads the text itself
            if(c=='S'||c=='C')fmt[m]=char(c+32);
        }
        if(!skip)wideTargets.push_back(textual&&(width?width==2:(c=='S'||c=='C')?!wideDefault:wideDefault));
        n=m-1;
    }
    // Wide targets get a host buffer filled with 0xff, a byte UTF-8 never
    // has: one written to starts with something else.
    auto args=static_cast<const uint64_t*>(arguments);
    std::vector<uint64_t> slots(args,args+wideTargets.size());
    std::vector<std::vector<char>> buffers(wideTargets.size());
    for(size_t k=0;k<wideTargets.size();++k)
        if(wideTargets[k]){buffers[k].assign(source.size()+2,char(0xff));slots[k]=reinterpret_cast<uint64_t>(buffers[k].data());}
    auto assigned=win___stdio_common_vsscanf(0,source.c_str(),Truncate,plain.c_str(),locale,slots.data());
    for(size_t k=0;k<wideTargets.size();++k) {
        if(!wideTargets[k]||uint8_t(buffers[k][0])==0xff)continue;
        size_t n=0;while(n<buffers[k].size()&&uint8_t(buffers[k][n])!=0xff&&buffers[k][n])++n;
        bool terminated=n<buffers[k].size()&&!buffers[k][n];
        auto wide=utf16(std::string(buffers[k].data(),n));
        auto to=reinterpret_cast<uint16_t*>(args[k]);
        std::memcpy(to,wide.data(),wide.size()*2);
        if(terminated)to[wide.size()]=0;
    }
    return assigned;
}

// Files by name, through the Win32 functions (the same mounts and errors).
extern "C" int32_t win__wremove(const uint16_t* path){return fromWin32(win_DeleteFileW(path));}
extern "C" int32_t win__wrename(const uint16_t* from,const uint16_t* to){return fromWin32(win_MoveFileExW(from,to,0));}
extern "C" int32_t win__wrmdir(const uint16_t* path){return fromWin32(win_RemoveDirectoryW(path));}
extern "C" int32_t win__wchdir(const uint16_t* path){return fromWin32(win_SetCurrentDirectoryW(path));}
extern "C" uint16_t* win__wgetcwd(uint16_t* buffer,int32_t size) {
    uint16_t path[1024];
    uint32_t n=win_GetCurrentDirectoryW(1024,path);
    if(!n||n>=1024){lastErrno=ERANGE;return nullptr;}
    if(!buffer) {
        size_t want=size>int32_t(n)?size_t(size):size_t(n)+1;
        buffer=static_cast<uint16_t*>(azimuth::heapAlloc(want*2,16,false));
        if(!buffer){lastErrno=ENOMEM;return nullptr;}
    }else if(size<=int32_t(n)){lastErrno=ERANGE;return nullptr;}
    putText(buffer,path,n);
    return buffer;
}

// msvcp140's time names (its _Locinfo).
extern "C" uint64_t win__Strftime(char* to,uint64_t size,const char* format,const void* time,void*){return win_strftime(to,size,format,time);}
extern "C" uint64_t win__Wcsftime(uint16_t* to,uint64_t size,const uint16_t* format,const void* time,void*){return win_wcsftime(to,size,format,time);}
extern "C" char* win__Getdays(void){return heapText<char>(joined(dayAbbr,dayName,7));}
extern "C" char* win__Getmonths(void){return heapText<char>(joined(monthAbbr,monthName,12));}
extern "C" uint16_t* win__W_Getdays(void){return heapText<uint16_t>(joined(dayAbbr,dayName,7));}
extern "C" uint16_t* win__W_Getmonths(void){return heapText<uint16_t>(joined(monthAbbr,monthName,12));}
extern "C" void* win__Gettnames(void){return timeNames();}
extern "C" void* win__W_Gettnames(void){return timeNames();}

// ---- The engine's file wrapper and the game's DLLs (title 1.56) -------------
// The engine wraps the game's fopen family and asks "the universal C
// runtime" by name for _errno, __doserrno and _wfopen_s, stopping when one
// is missing (azimuth+0x183a50 and 0x183bd0).
namespace {
thread_local uint32_t lastDosErrno=0;
}
// The operating system error behind the last CRT failure.
extern "C" uint32_t* win___doserrno(void){return &lastDosErrno;}
extern "C" int32_t win__wfopen_s(void** file,const uint16_t* path,const uint16_t* mode) {
    if(!file)return Einval;
    *file=nullptr;
    if(!path||!mode)return Einval;
    lastErrno=0;
    *file=win__wfopen(path,mode);
    if(*file)return 0;
    lastDosErrno=win_GetLastError();
    return lastErrno?lastErrno:ENOENT;
}
extern "C" int64_t win__wtoi64(const uint16_t* text) {
    return wideNumber<int64_t>(text,nullptr,[](const char* t,char** e){return win__strtoi64(t,e,10);});
}
extern "C" uint64_t win_wcstoull(const uint16_t* text,uint16_t** end,int32_t base) {
    return wideNumber<uint64_t>(text,end,[&](const char* t,char** e){return win__strtoui64(t,e,base);});
}
