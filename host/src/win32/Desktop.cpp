// The desktop libraries the engine loads as the game starts, beyond the
// Visual C++ runtime it ships in data\bin (title 0.60): what it takes from
// each (its "desktop dependencies"). Winsock's events are plain events;
// Media Foundation starts but makes no media, and the Windows Runtime has no
// classes: callers get the failure Windows gives for a missing component,
// and the log names what was asked for.
#include "Win32.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "exports.inc"
#undef EXPORT

using namespace azimuth::win32;

namespace {
constexpr int32_t NotImplemented=int32_t(0x80004001),ClassNotRegistered=int32_t(0x80040154);
}

// ---- ws2_32: WSAEVENTs are manual-reset events ---------------------------
extern "C" void* win_WSACreateEvent(void){return win_CreateEventW(nullptr,1,0,nullptr);}
extern "C" int32_t win_WSACloseEvent(void* event){return win_CloseHandle(event);}
extern "C" int32_t win_WSASetEvent(void* event){return win_SetEvent(event);}
extern "C" int32_t win_WSAResetEvent(void* event){return win_ResetEvent(event);}
// WSA_WAIT_EVENT_0 and WSA_WAIT_TIMEOUT have WAIT_OBJECT_0's and WAIT_TIMEOUT's values.
extern "C" uint32_t win_WSAWaitForMultipleEvents(uint32_t count,void* const* events,int32_t all,uint32_t milliseconds,int32_t alertable) {
    return win_WaitForMultipleObjectsEx(count,events,all,milliseconds,alertable);
}

// Winsock starts with no network: version 2.2, and the byte-order and IPv4
// text helpers the game's code is bound to. The error is the thread's last error.
// WSADATA (x64, 408 bytes): versions, max sockets and datagram size, vendor
// pointer at 8, description at 16, status at 273.
extern "C" int32_t win_WSAStartup(uint16_t,void* data) {
    if(!data)return 10014;   // WSAEFAULT
    auto p=static_cast<uint8_t*>(data);std::memset(p,0,408);
    uint16_t fields[4]={0x0202,0x0202,0,0};std::memcpy(p,fields,8);
    std::strcpy(reinterpret_cast<char*>(p+16),"WinSock 2.0");std::strcpy(reinterpret_cast<char*>(p+273),"Running");
    return 0;
}
extern "C" int32_t win_WSACleanup(void){return 0;}
extern "C" int32_t win_WSAGetLastError(void){return int32_t(win_GetLastError());}
extern "C" void win_WSASetLastError(int32_t error){setLastError(uint32_t(error));}
extern "C" uint32_t win_htonl(uint32_t value){return __builtin_bswap32(value);}
extern "C" uint16_t win_htons(uint16_t value){return __builtin_bswap16(value);}
extern "C" uint32_t win_ntohl(uint32_t value){return __builtin_bswap32(value);}
extern "C" uint16_t win_ntohs(uint16_t value){return __builtin_bswap16(value);}
// "a.b.c.d" to an address in network order; INADDR_NONE otherwise.
extern "C" uint32_t win_inet_addr(const char* text) {
    unsigned part[4];char end;
    if(!text||std::sscanf(text,"%u.%u.%u.%u%c",&part[0],&part[1],&part[2],&part[3],&end)!=4)return 0xffffffff;
    for(unsigned n:part)if(n>255)return 0xffffffff;
    return part[0]|(part[1]<<8)|(part[2]<<16)|(part[3]<<24);
}
extern "C" char* win_inet_ntoa(uint32_t address) {
    static thread_local char text[16];
    std::snprintf(text,sizeof text,"%u.%u.%u.%u",address&0xff,(address>>8)&0xff,(address>>16)&0xff,address>>24);
    return text;
}

// ---- Media Foundation ------------------------------------------------------
extern "C" int32_t win_MFStartup(uint32_t,uint32_t){log("MFStartup: Media Foundation sem decodificadores no host");return 0;}
extern "C" int32_t win_MFShutdown(void){return 0;}
extern "C" int32_t win_MFCreateMediaType(void** type) {
    if(type)*type=nullptr;
    log("MFCreateMediaType ainda sem implementacao");return NotImplemented;
}
extern "C" int32_t win_MFInitMediaTypeFromWaveFormatEx(void*,const void*,uint32_t) {
    log("MFInitMediaTypeFromWaveFormatEx ainda sem implementacao");return NotImplemented;
}
extern "C" int32_t win_MFCreateSourceReaderFromURL(const uint16_t* url,void*,void** reader) {
    if(reader)*reader=nullptr;
    log("MFCreateSourceReaderFromURL ainda sem implementacao: "+(url?utf8(url,length(url)):std::string("(nulo)")));
    return NotImplemented;
}

// Sockets (Forza Horizon 3, title 1.55): the host has no network, so no
// socket is ever made. socket() fails with WSAENETDOWN and everything that
// takes a socket with WSAENOTSOCK; names do not resolve. The address text
// helpers work.
namespace {
constexpr uint64_t InvalidSocket=~0ull;
constexpr int32_t SocketError=-1,WsaENotSock=10038,WsaEInval=10022,WsaENetDown=10050,WsaEFault=10014,
                  WsaEAfNoSupport=10047,WsaHostNotFound=11001;
constexpr int32_t AfInet=2,AfInet6=23;   // Windows' values
unsigned networkReports=0;
int32_t refuse(int32_t error,const char* call) {
    if(networkReports++<20)log(std::string("Winsock sem rede no host: ")+call+" -> erro "+std::to_string(error));
    setLastError(uint32_t(error));return SocketError;
}
}
extern "C" uint64_t win_socket(int32_t,int32_t,int32_t){refuse(WsaENetDown,"socket");return InvalidSocket;}
extern "C" uint64_t win_WSASocketW(int32_t,int32_t,int32_t,void*,uint32_t,uint32_t){refuse(WsaENetDown,"WSASocketW");return InvalidSocket;}
extern "C" uint64_t win_accept(uint64_t,void*,int32_t*){refuse(WsaENotSock,"accept");return InvalidSocket;}
extern "C" int32_t win_bind(uint64_t,const void*,int32_t){return refuse(WsaENotSock,"bind");}
extern "C" int32_t win_closesocket(uint64_t){return refuse(WsaENotSock,"closesocket");}
extern "C" int32_t win_connect(uint64_t,const void*,int32_t){return refuse(WsaENotSock,"connect");}
extern "C" int32_t win_getsockname(uint64_t,void*,int32_t*){return refuse(WsaENotSock,"getsockname");}
extern "C" int32_t win_getsockopt(uint64_t,int32_t,int32_t,char*,int32_t*){return refuse(WsaENotSock,"getsockopt");}
extern "C" int32_t win_setsockopt(uint64_t,int32_t,int32_t,const char*,int32_t){return refuse(WsaENotSock,"setsockopt");}
extern "C" int32_t win_ioctlsocket(uint64_t,int32_t,uint32_t*){return refuse(WsaENotSock,"ioctlsocket");}
extern "C" int32_t win_listen(uint64_t,int32_t){return refuse(WsaENotSock,"listen");}
extern "C" int32_t win_recv(uint64_t,char*,int32_t,int32_t){return refuse(WsaENotSock,"recv");}
extern "C" int32_t win_recvfrom(uint64_t,char*,int32_t,int32_t,void*,int32_t*){return refuse(WsaENotSock,"recvfrom");}
extern "C" int32_t win_send(uint64_t,const char*,int32_t,int32_t){return refuse(WsaENotSock,"send");}
extern "C" int32_t win_sendto(uint64_t,const char*,int32_t,int32_t,const void*,int32_t){return refuse(WsaENotSock,"sendto");}
extern "C" int32_t win_shutdown(uint64_t,int32_t){return refuse(WsaENotSock,"shutdown");}
extern "C" int32_t win_WSARecvFrom(uint64_t,void*,uint32_t,uint32_t*,uint32_t*,void*,int32_t*,void*,void*){return refuse(WsaENotSock,"WSARecvFrom");}
extern "C" int32_t win_WSASendTo(uint64_t,void*,uint32_t,uint32_t*,uint32_t,const void*,int32_t,void*,void*){return refuse(WsaENotSock,"WSASendTo");}
// fd_set: a 32-bit count (padded to 8 bytes) and up to 64 SOCKETs.
namespace {
uint32_t setCount(const void* set){uint32_t n=0;if(set)std::memcpy(&n,set,4);return n;}
}
extern "C" int32_t win_select(int32_t,void* readSet,void* writeSet,void* errorSet,const void*) {
    if(!setCount(readSet)&&!setCount(writeSet)&&!setCount(errorSet))return refuse(WsaEInval,"select");
    return refuse(WsaENotSock,"select");
}
extern "C" int32_t win___WSAFDIsSet(uint64_t s,void* set) {
    uint32_t n=std::min(setCount(set),64u);
    for(uint32_t k=0;k<n;++k){uint64_t member;std::memcpy(&member,static_cast<uint8_t*>(set)+8+k*8,8);if(member==s)return 1;}
    return 0;
}
extern "C" int32_t win_gethostname(char* name,int32_t size) {
    static const char host[]="playmuth";
    if(!name||size<int32_t(sizeof host)){setLastError(WsaEFault);return SocketError;}
    std::memcpy(name,host,sizeof host);return 0;
}
extern "C" void* win_gethostbyname(const char*){refuse(WsaHostNotFound,"gethostbyname");return nullptr;}
extern "C" void* win_gethostbyaddr(const char*,int32_t,int32_t){refuse(WsaHostNotFound,"gethostbyaddr");return nullptr;}
extern "C" int32_t win_getaddrinfo(const char* node,const char*,const void*,void** result) {
    if(result)*result=nullptr;
    refuse(WsaHostNotFound,(std::string("getaddrinfo ")+(node?node:"(nulo)")).c_str());
    return WsaHostNotFound;
}
extern "C" void win_freeaddrinfo(void*){}   // getaddrinfo never gives a list
extern "C" int32_t win_getnameinfo(const void*,int32_t,char*,uint32_t,char*,uint32_t,int32_t) {
    refuse(WsaHostNotFound,"getnameinfo");return WsaHostNotFound;
}
// inet_pton and inet_ntop (the host's own: the console's C library may not
// have them). Windows' family numbers.
namespace {
bool parseIpv4(const char* text,uint8_t out[4]) {
    unsigned part[4];int used=0;
    if(std::sscanf(text,"%3u.%3u.%3u.%3u%n",&part[0],&part[1],&part[2],&part[3],&used)!=4||text[used])return false;
    for(int n=0;n<4;++n){if(part[n]>255)return false;out[n]=uint8_t(part[n]);}
    for(auto p=text;*p;++p)if(*p!='.'&&(*p<'0'||*p>'9'))return false;
    return true;
}
// "a:b::c", with an IPv4 tail allowed.
bool parseIpv6(const char* text,uint8_t out[16]) {
    uint16_t words[8]={};int count=0,gap=-1;
    auto p=text;
    if(p[0]==':'){if(p[1]!=':')return false;}
    while(*p) {
        if(p[0]==':'&&p[1]==':'){if(gap>=0)return false;gap=count;p+=2;if(!*p)break;continue;}
        if(*p==':'){if(p==text)return false;++p;}
        auto end=p;while(std::isxdigit(uint8_t(*end)))++end;
        if(*end=='.') {
            if(count>6)return false;
            uint8_t v4[4];if(!parseIpv4(p,v4))return false;
            words[count++]=uint16_t(v4[0]<<8|v4[1]);words[count++]=uint16_t(v4[2]<<8|v4[3]);
            p+=std::strlen(p);break;
        }
        if(end==p||end-p>4||count>=8)return false;
        words[count++]=uint16_t(std::strtoul(std::string(p,end).c_str(),nullptr,16));
        p=end;
        if(*p&&*p!=':')return false;
    }
    if(gap<0&&count!=8)return false;
    if(gap>=0&&count>7)return false;
    uint16_t full[8]={};
    if(gap<0)std::memcpy(full,words,16);
    else{for(int n=0;n<gap;++n)full[n]=words[n];for(int n=gap;n<count;++n)full[8-(count-n)]=words[n];}
    for(int n=0;n<8;++n){out[2*n]=uint8_t(full[n]>>8);out[2*n+1]=uint8_t(full[n]);}
    return true;
}
}
extern "C" int32_t win_inet_pton(int32_t family,const char* text,void* address) {
    if(!text||!address){setLastError(WsaEFault);return SocketError;}
    if(family==AfInet)return parseIpv4(text,static_cast<uint8_t*>(address));
    if(family==AfInet6)return parseIpv6(text,static_cast<uint8_t*>(address));
    setLastError(WsaEAfNoSupport);return SocketError;
}
// IPv6 is written as eight groups, the longest run of zeros as "::".
extern "C" const char* win_inet_ntop(int32_t family,const void* address,char* text,uint64_t size) {
    if(!address||!text){setLastError(WsaEFault);return nullptr;}
    auto b=static_cast<const uint8_t*>(address);
    char out[48];
    if(family==AfInet)std::snprintf(out,sizeof out,"%u.%u.%u.%u",b[0],b[1],b[2],b[3]);
    else if(family==AfInet6) {
        uint16_t w[8];for(int n=0;n<8;++n)w[n]=uint16_t(b[2*n]<<8|b[2*n+1]);
        int best=-1,bestLength=1;
        for(int n=0;n<8;) {
            if(w[n]){++n;continue;}
            int m=n;while(m<8&&!w[m])++m;
            if(m-n>bestLength){best=n;bestLength=m-n;}
            n=m;
        }
        std::string t;
        for(int n=0;n<8;++n) {
            if(n==best){t+="::";n+=bestLength-1;continue;}
            if(!t.empty()&&t.back()!=':')t+=':';
            char group[8];std::snprintf(group,sizeof group,"%x",w[n]);t+=group;
        }
        std::snprintf(out,sizeof out,"%s",t.c_str());
    }else{setLastError(WsaEAfNoSupport);return nullptr;}
    if(std::strlen(out)+1>size){setLastError(WsaEInval);return nullptr;}
    std::memcpy(text,out,std::strlen(out)+1);
    return text;
}

// The game's Media Foundation source resolver: no media, as MFCreateMediaType.
extern "C" int32_t win_MFCreateSourceResolver(void** resolver) {
    if(resolver)*resolver=nullptr;
    log("MFCreateSourceResolver ainda sem implementacao");return NotImplemented;
}
// Which processors the audio threads may use: the host schedules its own.
extern "C" int32_t win_SetWasapiThreadAffinityMask(uint64_t){return 0;}

// ---- vccorlib110: GetActivationFactoryByPCWSTR(PCWSTR class, Guid&, void**) --
extern "C" int32_t win_vccorlibGetActivationFactoryByPCWSTR(const uint16_t* name,const void*,void** factory) {
    if(factory)*factory=nullptr;
    log("Windows Runtime: classe "+(name?utf8(name,length(name)):std::string("(nula)"))+" nao registrada no host");
    return ClassNotRegistered;
}
