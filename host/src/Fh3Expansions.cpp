// Converter format and Azimuth 1.0.4 package ABI documented by
// https://github.com/Charelene/FH3-Expansions (mod/fh3exp.c, azimuth-dlc).
#include "Fh3Expansions.h"
#include "win32/Win32.h"
#include <cstring>
#include <sys/stat.h>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "win32/exports.inc"
#undef EXPORT

namespace azimuth {
namespace {
struct Package {
    const char* manifest;
    const char* tree;
    uint64_t productRva;
    const char* version;
};
static_assert(sizeof(Package)==0x20);

struct Metadata {
    std::string manifest,tree,version;
};

std::string setting(const std::u16string& path,const char16_t* section,const char16_t* key) {
    auto wide=[](const char16_t* s){return reinterpret_cast<const uint16_t*>(s);};
    uint16_t value[260];
    auto count=win_GetPrivateProfileStringW(wide(section),wide(key),nullptr,value,260,wide(path.c_str()));
    return win32::utf8(value,count);
}

bool digest(const std::string& text) {
    return text.size()==64&&text.find_first_not_of("0123456789abcdef")==std::string::npos;
}
}

void registerFh3Expansions() {
    const auto& engine=win32::process();
    auto dir=engine.modulePath.substr(0,engine.modulePath.find_last_of(u"\\/")+1);
    auto path=dir+u"fh3-expansions.ini";
    struct stat info;
    if(stat(win32::hostPath(path).c_str(),&info)||!S_ISREG(info.st_mode))return;
    if(setting(dir+u"data\\azimuth.ini",u"title-4ce1dfab",u"folder").empty())return;

    // The game product RVAs are for FH3 1.0.125.0. Azimuth validates the
    // installed files against the converter's original hashes at startup.
    static constexpr struct {const char16_t* section;uint64_t productRva;} known[]={
        {u"Microsoft.ForzaHorizon3BlizzardMountain",0x2d30d30},
        {u"Microsoft.ForzaHorizon3HotWheels",0x2d30d80}
    };
    constexpr uint64_t recordRva=0x6c4220,titleIdRva=0x6c1460;
    if(engine.imageSize!=0x8a2000)return;
    auto record=engine.imageBase+recordRva;
    auto titleId=engine.imageBase+titleIdRva;
    auto list=reinterpret_cast<uint64_t*>(record+0x7f8);
    if(*reinterpret_cast<const uint64_t*>(record)!=titleId||
       std::memcmp(reinterpret_cast<const void*>(titleId),u"4ce1dfab",16)||list[0]||list[1]) {
        win32::log("FH3 Expansions: unexpected title record or existing list");
        return;
    }

    // The engine retains these pointers for the lifetime of the process.
    static Metadata metadata[2];
    static Package packages[2];
    size_t count=0;
    for(const auto& expansion:known) {
        auto& data=metadata[count];
        data.manifest=setting(path,expansion.section,u"manifest");
        data.tree=setting(path,expansion.section,u"tree");
        data.version=setting(path,expansion.section,u"version");
        if(data.manifest.empty()&&data.tree.empty()&&data.version.empty())continue;
        auto name=win32::utf8(reinterpret_cast<const uint16_t*>(expansion.section),
                              std::char_traits<char16_t>::length(expansion.section));
        if(!digest(data.manifest)||!digest(data.tree)||data.version.empty()||data.version.size()>23||
           data.version.find_first_not_of("0123456789.")!=std::string::npos) {
            win32::log("FH3 Expansions: invalid metadata for "+name);
            continue;
        }
        packages[count++]={data.manifest.c_str(),data.tree.c_str(),expansion.productRva,data.version.c_str()};
        win32::log("FH3 Expansions: "+name+" "+data.version);
    }
    if(!count)return;
    uint32_t previous=0;
    constexpr uint32_t PageReadWrite=4;
    if(!win_VirtualProtect(list,16,PageReadWrite,&previous)) {
        win32::log("FH3 Expansions: could not update package list");
        return;
    }
    list[0]=reinterpret_cast<uint64_t>(packages);
    list[1]=count;
    uint32_t ignored;
    if(!win_VirtualProtect(list,16,previous,&ignored))
        win32::stopGuest("FH3 Expansions: could not restore package list protection");
    win32::log("FH3 Expansions: registered "+std::to_string(count)+" package(s) for validation");
}
}
