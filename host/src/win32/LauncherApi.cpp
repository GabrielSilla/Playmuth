#include "Win32.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <new>
#include "../HostHeap.h"
#include "../Modules.h"
#include "../guest_abi.h"
#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "exports.inc"
#undef EXPORT
using namespace azimuth::win32;
extern "C" void* win_CommandLineToArgvW(const uint16_t* command,int32_t* count){
    if(!command||!count){setLastError(ErrorInvalidParameter);return nullptr;}
    std::u16string line(reinterpret_cast<const char16_t*>(command));
    if(line.empty())line=u"E:\\PC\\FH2\\azimuth.exe";
    std::vector<std::u16string> args;size_t at=0;
    if(line[0]==u' '||line[0]==u'\t')args.emplace_back();
    while(at<line.size()){
        while(at<line.size()&&(line[at]==u' '||line[at]==u'\t'))++at;
        if(at==line.size())break;
        std::u16string arg;bool quoted=false;
        while(at<line.size()){
            if(!quoted&&(line[at]==u' '||line[at]==u'\t'))break;
            size_t slash=0;while(at<line.size()&&line[at]==u'\\'){++at;++slash;}
            if(at<line.size()&&line[at]==u'"'){
                arg.append(slash/2,u'\\');
                if(slash%2)arg+=u'"';else quoted=!quoted;
                ++at;
            }else {arg.append(slash,u'\\');if(at<line.size()){if(!quoted&&(line[at]==u' '||line[at]==u'\t'))break;arg+=line[at++];}}
        }
        args.push_back(std::move(arg));
    }
    size_t bytes=(args.size()+1)*sizeof(void*);for(auto& arg:args)bytes+=(arg.size()+1)*2;
    auto array=static_cast<uint16_t**>(win_HeapAlloc(nullptr,0,bytes));if(!array)return nullptr;
    auto text=reinterpret_cast<uint16_t*>(array+args.size()+1);
    for(size_t n=0;n<args.size();++n){array[n]=text;std::memcpy(text,args[n].c_str(),(args[n].size()+1)*2);text+=args[n].size()+1;}
    array[args.size()]=nullptr;*count=int32_t(args.size());return array;
}
extern "C" int32_t win_GetUserPreferredUILanguages(uint32_t flags,uint32_t* count,uint16_t* text,uint32_t* size){
    if(!count||!size){setLastError(ErrorInvalidParameter);return 0;}
    const char16_t* languages=(flags&4)?u"0409\0":u"en-US\0";
    uint32_t needed=(flags&4)?6:7;auto capacity=*size;*size=needed;*count=1;
    if(!text)return 1;
    if(capacity<needed){setLastError(ErrorInsufficientBuffer);return 0;}
    std::memcpy(text,languages,needed*2);return 1;
}
extern "C" int32_t win_EqualRect(const int32_t* a,const int32_t* b){return a&&b&&!std::memcmp(a,b,16);}
extern "C" int32_t win_IntersectRect(int32_t* out,const int32_t* a,const int32_t* b){
    if(!out||!a||!b)return 0;
    int32_t result[]={std::max(a[0],b[0]),std::max(a[1],b[1]),std::min(a[2],b[2]),std::min(a[3],b[3])};
    if(result[0]>=result[2]||result[1]>=result[3]){std::memset(out,0,16);return 0;}
    std::memcpy(out,result,16);return 1;
}
extern "C" int32_t win_PtInRect(const int32_t* r,uint64_t point){int32_t x=int32_t(point),y=int32_t(point>>32);return r&&x>=r[0]&&x<r[2]&&y>=r[1]&&y<r[3];}
extern "C" int32_t win_GetDisplayConfigBufferSizes(uint32_t,uint32_t* paths,uint32_t* modes){if(paths)*paths=0;if(modes)*modes=0;return 50;}
extern "C" int32_t win_QueryDisplayConfig(uint32_t,uint32_t*,void*,uint32_t*,void*,void*){return 50;}
extern "C" int32_t win_DisplayConfigGetDeviceInfo(void*){return 50;}
extern "C" void* win_RegisterDeviceNotificationW(void*,void*,uint32_t){setLastError(120);return nullptr;}
// DWriteCreateFactory: Dwrite.cpp.
extern "C" int32_t win_DirectInput8Create(void*,uint32_t,const void*,void** out,void*){if(out)*out=nullptr;return int32_t(0x80040154);}
extern "C" void* win_ShellExecuteW(void*,const uint16_t*,const uint16_t*,const uint16_t*,const uint16_t*,int32_t){setLastError(1155);return reinterpret_cast<void*>(31);}
namespace {struct MtaCookie:Object {};struct StringReference {const uint16_t* text;uint32_t size;};}
extern "C" int32_t win_CoIncrementMTAUsage(void** cookie){if(!cookie)return int32_t(0x80004003);*cookie=addHandle(std::make_shared<MtaCookie>());return 0;}
extern "C" int32_t win_CoDecrementMTAUsage(void* cookie){if(!findHandleOf<MtaCookie>(cookie))return int32_t(0x80070057);removeHandle(cookie);return 0;}
extern "C" int32_t win_WindowsCreateStringReference(const uint16_t* source,uint32_t size,void* header,void** string){
    if(!header||!string||(!source&&size))return int32_t(0x80070057);
    *string=nullptr;if(!size)return 0;if(source[size])return int32_t(0x80000017);
    std::memset(header,0,24);*static_cast<StringReference*>(header)={source,size};*string=header;return 0;
}
// HSTRINGs (the game's combase imports, title 1.55). A reference string is
// the caller's 24-byte header holding a StringReference (its other fields
// zero); a string the host makes is a heap block that starts the same way,
// marked as its own, with a reference count and the terminated text after it.
namespace {
constexpr int32_t InvalidArgument=int32_t(0x80070057),OutOfMemory=int32_t(0x8007000e);
constexpr uint32_t OwnedString=0x48535452;   // "RTSH"
struct OwnedHString {const uint16_t* text;uint32_t size;uint32_t mark;std::atomic<int32_t> references;uint16_t data[1];};
const uint16_t emptyText[1]={0};
const uint16_t* textOf(void* string,uint32_t& size) {
    if(!string){size=0;return emptyText;}
    auto reference=static_cast<StringReference*>(string);
    size=reference->size;return reference->text;
}
int32_t makeString(const uint16_t* a,uint32_t aSize,const uint16_t* b,uint32_t bSize,void** out) {
    *out=nullptr;
    uint64_t size=uint64_t(aSize)+bSize;
    if(!size)return 0;
    if(size>0x7fffffff)return InvalidArgument;
    auto block=static_cast<OwnedHString*>(azimuth::heapAlloc(offsetof(OwnedHString,data)+(size+1)*2,16,false));
    if(!block)return OutOfMemory;
    if(aSize)std::memcpy(block->data,a,aSize*2u);
    if(bSize)std::memcpy(block->data+aSize,b,bSize*2u);
    block->data[size]=0;
    block->text=block->data;block->size=uint32_t(size);block->mark=OwnedString;
    new(&block->references) std::atomic<int32_t>(1);
    *out=block;return 0;
}
bool owned(void* string){return string&&static_cast<OwnedHString*>(string)->mark==OwnedString;}
}
extern "C" int32_t win_WindowsCreateString(const uint16_t* source,uint32_t size,void** string) {
    if(!string)return InvalidArgument;
    *string=nullptr;
    if(!source&&size)return int32_t(0x80004003);   // E_POINTER
    return makeString(source,size,nullptr,0,string);
}
extern "C" int32_t win_WindowsDeleteString(void* string) {
    if(owned(string)&&static_cast<OwnedHString*>(string)->references.fetch_sub(1)==1)azimuth::heapFree(string);
    return 0;
}
// A reference string is copied; the host's own gains a reference.
extern "C" int32_t win_WindowsDuplicateString(void* string,void** copy) {
    if(!copy)return InvalidArgument;
    *copy=nullptr;
    if(!string)return 0;
    if(owned(string)){static_cast<OwnedHString*>(string)->references.fetch_add(1);*copy=string;return 0;}
    uint32_t size;auto text=textOf(string,size);
    return makeString(text,size,nullptr,0,copy);
}
extern "C" uint32_t win_WindowsGetStringLen(void* string){uint32_t size;textOf(string,size);return size;}
extern "C" const uint16_t* win_WindowsGetStringRawBuffer(void* string,uint32_t* size) {
    uint32_t n;auto text=textOf(string,n);
    if(size)*size=n;
    return text;
}
extern "C" int32_t win_WindowsCompareStringOrdinal(void* a,void* b,int32_t* result) {
    if(!result)return InvalidArgument;
    uint32_t aSize,bSize;auto x=textOf(a,aSize),y=textOf(b,bSize);
    for(uint32_t n=0;n<aSize&&n<bSize;++n)if(x[n]!=y[n]){*result=x[n]<y[n]?-1:1;return 0;}
    *result=aSize<bSize?-1:aSize>bSize?1:0;
    return 0;
}
extern "C" int32_t win_WindowsConcatString(void* a,void* b,void** out) {
    if(!out)return InvalidArgument;
    uint32_t aSize,bSize;auto x=textOf(a,aSize),y=textOf(b,bSize);
    return makeString(x,aSize,y,bSize,out);
}
// Windows Runtime errors: logged. A fail-fast ends the process on Windows.
extern "C" int32_t win_RoReportUnhandledError(void*){log("WinRT: RoReportUnhandledError ("+codeCallers()+")");return 0;}
extern "C" void win_RoFailFastWithErrorContext(int32_t result) {
    char text[16];std::snprintf(text,sizeof text,"0x%08x",uint32_t(result));
    stopGuest(std::string("WinRT: RoFailFastWithErrorContext(")+text+")");
}
// The error object is not kept: GetRestrictedErrorInfo is not served.
extern "C" int32_t win_SetRestrictedErrorInfo(void*){return 0;}
// The process has one apartment (the MTA), so one context.
extern "C" int32_t win_CoGetContextToken(uint64_t* token) {
    if(!token)return int32_t(0x80004003);
    *token=0x4d5441;return 0;
}
// The rest of the game DLLs' combase (title 1.56).
extern "C" int32_t win_WindowsIsStringEmpty(void* string){return win_WindowsGetStringLen(string)==0;}
extern "C" int32_t win_WindowsStringHasEmbeddedNull(void* string,int32_t* result) {
    if(!result)return InvalidArgument;
    uint32_t size;auto text=textOf(string,size);
    *result=0;
    for(uint32_t n=0;n<size;++n)if(!text[n]){*result=1;break;}
    return 0;
}
// Error origination keeps no error object (GetRestrictedErrorInfo is not
// served): the error is logged and FALSE says none was recorded.
namespace {
unsigned originReports=0;
void reportOrigin(const char* call,int32_t error,const std::string& message) {
    if(originReports++>=40)return;
    char code[16];std::snprintf(code,sizeof code,"0x%08x",uint32_t(error));
    log(std::string("WinRT: ")+call+" "+code+(message.empty()?"":": "+message));
}
}
extern "C" int32_t win_RoOriginateError(int32_t error,void* message) {
    uint32_t size;auto text=textOf(message,size);
    reportOrigin("RoOriginateError",error,utf8(text,size));
    return 0;
}
extern "C" int32_t win_RoOriginateErrorW(int32_t error,uint32_t size,const uint16_t* message) {
    reportOrigin("RoOriginateErrorW",error,message?utf8(message,size?size:length(message)):std::string());
    return 0;
}
extern "C" int32_t win_RoTransformError(int32_t oldError,int32_t newError,void* message) {
    uint32_t size;auto text=textOf(message,size);
    char codes[40];std::snprintf(codes,sizeof codes,"0x%08x -> 0x%08x",uint32_t(oldError),uint32_t(newError));
    reportOrigin("RoTransformError",newError,std::string(codes)+(size?" "+utf8(text,size):std::string()));
    return 0;
}
// CoCreateInstanceEx: CoCreateInstance for the first interface, then
// QueryInterface for the others. MULTI_QI: IID*, IUnknown*, HRESULT (24 bytes).
extern "C" int32_t win_CoCreateInstanceEx(const void* clsid,void* outer,uint32_t context,void*,uint32_t count,void* results) {
    if(!count||!results)return InvalidArgument;
    auto entry=[&](uint32_t n){return static_cast<uint8_t*>(results)+size_t(n)*24;};
    auto iidOf=[&](uint32_t n){const void* iid;std::memcpy(&iid,entry(n),8);return iid;};
    auto set=[&](uint32_t n,void* object,int32_t result){std::memcpy(entry(n)+8,&object,8);std::memcpy(entry(n)+16,&result,4);};
    void* object=nullptr;
    int32_t created=win_CoCreateInstance(clsid,outer,context,iidOf(0),&object);
    if(created<0){for(uint32_t n=0;n<count;++n)set(n,nullptr,created);return created;}
    set(0,object,0);
    uint32_t got=1;
    for(uint32_t n=1;n<count;++n) {
        void* other=nullptr;
        void* const* vtable;std::memcpy(&vtable,object,8);
        auto result=int32_t(guestCall8(vtable[0],uint64_t(object),uint64_t(iidOf(n)),uint64_t(&other),0,0,0,0,0));
        set(n,result<0?nullptr:other,result);
        if(result>=0)++got;
    }
    return got==count?0:0x00080012;   // CO_S_NOTALLINTERFACES
}
// "{XXXXXXXX-XXXX-XXXX-XXXX-XXXXXXXXXXXX}": the characters with the null, or 0.
extern "C" int32_t win_StringFromGUID2(const uint8_t* guid,uint16_t* text,int32_t size) {
    if(!guid||!text||size<39)return 0;
    uint32_t a;uint16_t b,c;std::memcpy(&a,guid,4);std::memcpy(&b,guid+4,2);std::memcpy(&c,guid+6,2);
    char out[40];
    std::snprintf(out,sizeof out,"{%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}",a,b,c,
                  guid[8],guid[9],guid[10],guid[11],guid[12],guid[13],guid[14],guid[15]);
    for(int n=0;n<39;++n)text[n]=uint8_t(out[n]);
    return 39;
}
int32_t gamepadStatics(const void* id,void** out);   // Xinput.cpp
extern "C" int32_t win_RoGetActivationFactory(void* name,const void* id,void** out){
    if(out)*out=nullptr;
    auto reference=static_cast<StringReference*>(name);
    static const std::u16string gamepad=u"Windows.Gaming.Input.Gamepad";
    if(reference&&std::u16string(reinterpret_cast<const char16_t*>(reference->text),reference->size)==gamepad)return gamepadStatics(id,out);
    log("WinRT: classe nao registrada: "+(reference?utf8(reference->text,reference->size):std::string("(vazia)")));
    return int32_t(0x80040154);
}
extern "C" uint32_t win_timeBeginPeriod(uint32_t period) {
    // The first forwarded timer request follows the adapter's startup checks.
    static std::atomic<bool> reported{false};
    if(!reported.exchange(true)) {
        if(auto module=azimuth::findModule("winmm")) {
            auto status=azimuth::moduleExport(module,"Fh2TweaksStatus");
            if(status) {
                auto text=reinterpret_cast<const char*>(guestCall8(status,0,0,0,0,0,0,0,0));
                if(text)log(std::string("Extra Options: ")+text);
            }
        }
    }
    return period>=1&&period<=1000?0:97;
}
extern "C" uint32_t win_timeEndPeriod(uint32_t period){return period>=1&&period<=1000?0:97;}
extern "C" int32_t win_TzSpecificLocalTimeToSystemTime(const void*,const uint16_t* in,uint16_t* out){if(!in||!out)return 0;std::memcpy(out,in,16);return 1;}
