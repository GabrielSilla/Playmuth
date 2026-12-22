// The console's storage as Windows drives, so Azimuth's own folder choices
// (a game's folder, its content packages, data\azimuth.ini) can name any of
// them. Each root keeps one letter whatever is plugged in, so a saved folder
// names the same place after a reboot or a replug. E: stays the engine's
// drive (main.cpp); these come after its mounts.
#include "Win32.h"
#include <sys/stat.h>

namespace azimuth::win32 {
namespace {
struct Known {char16_t letter;const char* path;const char* label;bool removable;};
const Known known[]={
    {u'D',"/data","Internal storage",false},
    {u'F',"/mnt/ext0","Extended storage 1",false},{u'G',"/mnt/ext1","Extended storage 2",false},
    {u'S',"/mnt/usb0","USB 1",true},{u'T',"/mnt/usb1","USB 2",true},{u'U',"/mnt/usb2","USB 3",true},{u'V',"/mnt/usb3","USB 4",true},
    {u'W',"/mnt/usb4","USB 5",true},{u'X',"/mnt/usb5","USB 6",true},{u'Y',"/mnt/usb6","USB 7",true},{u'Z',"/mnt/usb7","USB 8",true},
};
}
std::vector<Drive> storageDrives(const std::string& prefix) {
    std::vector<Drive> drives;
    for(auto const& k:known)drives.push_back({k.letter,prefix+k.path,k.label,k.removable});
    return drives;
}
bool driveReady(const Drive& drive) {
    struct stat info;
    return stat(drive.host.c_str(),&info)==0&&S_ISDIR(info.st_mode);
}
const Drive* driveOf(char16_t letter) {
    if(letter>=u'a'&&letter<=u'z')letter=char16_t(letter-32);
    for(auto const& d:process().drives)if(d.letter==letter)return &d;
    return nullptr;
}
// Each root: whether it is there, and whether the title may list it. Also
// what /mnt holds, for roots the table does not know yet.
std::string storageReport(const std::vector<Drive>& drives,const std::string& mnt) {
    std::string out;
    for(auto const& d:drives) {
        struct stat info;
        out+=" ";out+=char(d.letter);out+=": "+d.host;
        if(stat(d.host.c_str(),&info)){out+=" ausente (errno "+std::to_string(errno)+");";continue;}
        std::vector<std::string> names;int error=0;
        if(listFolder(d.host,names,error))out+=" "+std::to_string(names.size())+" nomes;";
        else out+=" sem listagem (errno "+std::to_string(error)+");";
    }
    std::vector<std::string> names;int error=0;
    if(listFolder(mnt,names,error)) {
        out+=" | "+mnt+":";
        for(auto const& n:names)if(n!="."&&n!="..")out+=" "+n;
    }else out+=" | "+mnt+": sem listagem (errno "+std::to_string(error)+")";
    return out;
}
}
