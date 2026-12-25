// Storage drives (Storage.cpp): the console's roots under a fake prefix, some
// present and some not, seen through the Win32 calls Azimuth and its DLLs use.
#include "../src/Teb.h"
#include "../src/win32/Win32.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>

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
std::set<std::u16string> found(const char16_t* pattern) {
    std::set<std::u16string> names;uint8_t data[592];
    auto h=win_FindFirstFileW(w(pattern),data);
    if(h==reinterpret_cast<void*>(-1))return names;
    do names.insert(reinterpret_cast<const char16_t*>(data+44));while(win_FindNextFileW(h,data));
    win_FindClose(h);return names;
}
}

int main() {
    azimuth::ProcessBlock processBlock(0);
    azimuth::ThreadBlock thread(processBlock,nullptr,nullptr,256);
    if(thread.enter()){std::fprintf(stderr,"gs nao configurado\n");return 1;}
    char temp[]="/tmp/azimuth-storage-test-XXXXXX";
    if(!mkdtemp(temp))return 1;
    const std::string root=temp;
    std::filesystem::create_directories(root+"/data/azimuth-ps5/data");
    std::filesystem::create_directories(root+"/mnt/ext0/Games/FH3/Mount");
    std::filesystem::create_directories(root+"/mnt/usb1/FH2Storm");
    std::ofstream(root+"/mnt/ext0/Games/FH3/Mount/AppxManifest.xml")<<"x\n";
    namespace w32=azimuth::win32;
    auto drives=w32::storageDrives(root);
    std::vector<w32::Mount> mounts{{u"E:\\PC\\FH2",root+"/data/azimuth-ps5"}};
    for(auto const& d:drives)mounts.push_back({std::u16string(1,d.letter)+u":",d.host});
    w32::Process process{0,0,u"E:\\PC\\FH2\\azimuth.exe","azimuth.exe",mounts,u"E:\\PC\\FH2",{}};
    process.drives=drives;w32::configure(process);

    auto mask=win_GetLogicalDrives();
    auto has=[&](char c){return (mask>>(c-'A'))&1;};
    check(has('E')&&has('D')&&has('F')&&has('T')&&!has('G')&&!has('S')&&!has('C'),"GetLogicalDrives: E, D, F e T presentes; G e S ausentes");
    check(win_GetDriveTypeW(w(u"D:\\"))==3&&win_GetDriveTypeW(w(u"T:\\"))==2&&win_GetDriveTypeW(w(u"G:\\"))==1&&win_GetDriveTypeW(w(u"E:\\"))==3,
          "GetDriveTypeW: interno fixo, USB removivel, ausente sem raiz");
    auto d=found(u"D:\\*");
    check(d.count(u"azimuth-ps5")==1,"D:\\* lista a raiz do armazenamento interno");
    check(found(u"F:\\Games\\FH3\\Mount\\*").count(u"AppxManifest.xml")==1,"F:\\Games\\FH3\\Mount lista o AppxManifest.xml do jogo");
    check(found(u"T:\\*").count(u"FH2Storm")==1,"T:\\ (USB 2) lista um pacote de conteudo");
    check(win_GetFileAttributesW(w(u"G:\\anything"))==0xffffffffu,"caminho em unidade ausente falha sem travar");
    check(win_GetFileAttributesW(w(u"E:\\PC\\FH2\\data"))==0x10,"E:\\PC\\FH2 continua o motor");
    uint16_t list[256]={};auto n=win_QueryDosDeviceW(nullptr,list,256);
    std::u16string all(reinterpret_cast<const char16_t*>(list),n);
    check(all.find(u"D:")!=std::u16string::npos&&all.find(u"F:")!=std::u16string::npos&&all.find(u"T:")!=std::u16string::npos&&all.find(u"G:")==std::u16string::npos,
          "QueryDosDeviceW lista so as unidades presentes");
    auto report=w32::storageReport(drives,root+"/mnt");
    std::printf("relatorio:%s\n",report.c_str());
    check(report.find("G: "+root+"/mnt/ext1 ausente")!=std::string::npos&&report.find("ext0")!=std::string::npos,"relatorio marca raizes ausentes e lista /mnt");
    std::filesystem::remove_all(root);
    if(failures){std::printf("%d falha(s)\n",failures);return 1;}
    std::printf("OK: storage drives, presence, drive types, listings, QueryDosDevice and report\n");
    return 0;
}
