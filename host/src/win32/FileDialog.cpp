// Windows' common file dialog (CLSID_FileOpenDialog/FileSaveDialog,
// IFileDialog) and IShellItem, for Azimuth's "Choose folder", "Add content
// packages", "Locate folder" and picture choices. Without them its dialog
// failed with REGDB_E_CLASSNOTREG (0x80040154) and no folder could be picked.
// Show runs the controller's browser (FolderBrowser.cpp) over the launcher.
#include "Win32.h"
#include "FileDialogAbi.h"
#include "FolderBrowser.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "exports.inc"
#undef EXPORT

using namespace azimuth::win32;
namespace {
struct Guid {uint32_t a;uint16_t b,c;uint8_t d[8];};
constexpr Guid UnknownId{0x00000000,0x0000,0x0000,{0xc0,0,0,0,0,0,0,0x46}};
constexpr Guid ModalWindowId{0xb4db1657,0x70d7,0x485e,{0x8e,0x3e,0x6f,0xcb,0x5a,0x5c,0x18,0x02}};
constexpr Guid FileDialogId{0x42f85136,0xdb7e,0x439c,{0x85,0xf1,0xe4,0x07,0x5d,0x13,0x5f,0xc8}};
constexpr Guid ShellItemId{0x43826d1e,0xe718,0x42ee,{0xbc,0x55,0xa1,0xe2,0x61,0xc3,0x7b,0xfe}};
constexpr Guid OpenDialogClass{0xdc1c5a9c,0xe88a,0x4dde,{0xa5,0xa1,0x60,0xf8,0x2a,0x20,0xae,0xf7}};
constexpr Guid SaveDialogClass{0xc0b4e2f3,0xba21,0x4773,{0x8d,0xba,0x33,0x5e,0xc9,0x46,0xeb,0x8b}};
bool same(const void* a,const Guid& b){return a&&!std::memcmp(a,&b,sizeof b);}
constexpr int32_t Ok=0,NotImplemented=int32_t(0x80004001),NoInterface=int32_t(0x80004002),Pointer=int32_t(0x80004003),
                  Fail=int32_t(0x80004005),Unexpected=int32_t(0x8000ffff),InvalidArgument=int32_t(0x80070057),
                  FileNotFound=int32_t(0x80070002),Cancelled=int32_t(0x800704c7),OutOfMemory=int32_t(0x8007000e);
constexpr uint32_t PickFolders=0x20;

struct Com {const void* const* vtable;std::atomic<uint32_t> references{1};};
struct Dialog:Com {
    bool save=false;uint32_t options=0,typeIndex=1;
    std::u16string title,fileName,extension,folder,defaultFolder,result;
    std::vector<std::u16string> patterns;
};
struct Item:Com {std::u16string path;};
Com* com(void* self){return static_cast<Com*>(self);}
Dialog* dialog(void* self){return static_cast<Dialog*>(self);}
std::u16string textOf(const uint16_t* s){return s?std::u16string(reinterpret_cast<const char16_t*>(s),length(s)):std::u16string();}
std::string utf8Of(const std::u16string& s){return utf8(reinterpret_cast<const uint16_t*>(s.data()),s.size());}
void* newItem(const std::u16string& path){auto i=new Item;i->vtable=guestShellItemVtable;i->path=path;return i;}
int32_t copyText(const std::u16string& text,uint16_t** out) {
    if(!out)return Pointer;
    *out=static_cast<uint16_t*>(win_CoTaskMemAlloc((text.size()+1)*2));
    if(!*out)return OutOfMemory;
    std::memcpy(*out,text.c_str(),(text.size()+1)*2);
    return Ok;
}
std::u16string itemPath(void* item){return item&&com(item)->vtable==guestShellItemVtable?static_cast<Item*>(item)->path:std::u16string();}
}

extern "C" {
int32_t win_SHGetKnownFolderPath(const void* id,uint32_t flags,void* token,uint16_t** out) {
    constexpr Guid Music{0x4bd8d571,0x6d19,0x48d3,{0xbe,0x97,0x42,0x22,0x20,0x08,0x0e,0x43}};
    if(!out)return Pointer;
    *out=nullptr;
    if(token||!same(id,Music)||flags)return NotImplemented;
    // Expose the music folder beside the engine through its existing mount.
    const auto& engine=process().modulePath;
    auto slash=engine.find_last_of(u"\\/");
    if(slash==engine.npos)return FileNotFound;
    return copyText(engine.substr(0,slash+1)+u"music",out);
}
int32_t fileDialogMissing(const char* object,uint32_t slot) {
    log(std::string("Dialogo de arquivos: ")+object+" slot "+std::to_string(slot)+" ainda sem implementacao (E_NOTIMPL)");
    return NotImplemented;
}
int32_t fd_QueryInterface(void* self,const void* id,void** out) {
    if(!out)return Pointer;
    *out=nullptr;
    auto o=com(self);bool item=o->vtable==guestShellItemVtable;
    if(!same(id,UnknownId)&&!(item?same(id,ShellItemId):same(id,ModalWindowId)||same(id,FileDialogId)))return NoInterface;
    ++o->references;*out=o;return Ok;
}
uint32_t fd_AddRef(void* self){return ++com(self)->references;}
uint32_t fd_Release(void* self) {
    auto o=com(self);uint32_t left=--o->references;
    if(!left){if(o->vtable==guestShellItemVtable)delete static_cast<Item*>(o);else delete dialog(o);}
    return left;
}
int32_t fd_Show(void* self,void*) {
    auto d=dialog(self);
    auto mode=d->options&PickFolders?FolderBrowser::Mode::Folder:d->save?FolderBrowser::Mode::Save:FolderBrowser::Mode::Open;
    auto start=d->folder.empty()?d->defaultFolder:d->folder;
    log("Dialogo de arquivos: "+std::string(mode==FolderBrowser::Mode::Folder?"pasta":d->save?"salvar":"abrir")+" \""+utf8Of(d->title)+
        "\", opcoes 0x"+[&]{char t[16];std::snprintf(t,sizeof t,"%x",d->options);return std::string(t);}()+", a partir de \""+utf8Of(start)+"\"");
    d->result.clear();
#ifdef FILE_DIALOG_TEST
    if(const char* choice=std::getenv("PLAYMUTH_TEST_CHOICE")) {
        if(std::strcmp(choice,"cancel")==0)return Cancelled;
        d->result=fullPath(utf16(choice));
        return Ok;
    }
#endif
    FolderBrowser browser(mode,d->title,start,d->patterns,d->fileName);
    if(!runBrowser(browser)){log("Dialogo de arquivos: sem tela para mostrar o navegador");return Fail;}
    if(!browser.chosen()){log("Dialogo de arquivos: cancelado");return Cancelled;}
    d->result=browser.result();
    if(d->save&&!d->extension.empty()&&d->result.find(u'.',d->result.find_last_of(u'\\')+1)==std::u16string::npos)d->result+=u"."+d->extension;
    log("Dialogo de arquivos: escolhido "+utf8Of(d->result));
    return Ok;
}
// COMDLG_FILTERSPEC: a name and a spec ("*.png;*.jpg"), 16 bytes each.
int32_t fd_SetFileTypes(void* self,uint32_t count,const void* specs) {
    if(count&&!specs)return InvalidArgument;
    auto d=dialog(self);d->patterns.clear();
    auto entries=static_cast<const uint16_t* const*>(specs);
    for(uint32_t n=0;n<count;++n) {
        auto spec=textOf(entries[n*2+1]);size_t at=0;
        while(at<=spec.size()) {
            auto end=spec.find(u';',at);if(end==std::u16string::npos)end=spec.size();
            auto part=spec.substr(at,end-at);
            while(!part.empty()&&part.front()==u' ')part.erase(0,1);
            if(!part.empty())d->patterns.push_back(part);
            at=end+1;
        }
    }
    return Ok;
}
int32_t fd_SetFileTypeIndex(void* self,uint32_t index){dialog(self)->typeIndex=index;return Ok;}
int32_t fd_GetFileTypeIndex(void* self,uint32_t* index){if(!index)return Pointer;*index=dialog(self)->typeIndex;return Ok;}
int32_t fd_SetOptions(void* self,uint32_t options){dialog(self)->options=options;return Ok;}
int32_t fd_GetOptions(void* self,uint32_t* options){if(!options)return Pointer;*options=dialog(self)->options;return Ok;}
int32_t fd_SetDefaultFolder(void* self,void* item){if(!item)return InvalidArgument;dialog(self)->defaultFolder=itemPath(item);return Ok;}
int32_t fd_SetFolder(void* self,void* item){if(!item)return InvalidArgument;dialog(self)->folder=itemPath(item);return Ok;}
int32_t fd_SetFileName(void* self,const uint16_t* name){dialog(self)->fileName=textOf(name);return Ok;}
int32_t fd_GetFileName(void* self,uint16_t** name){return copyText(dialog(self)->fileName,name);}
int32_t fd_SetTitle(void* self,const uint16_t* title){dialog(self)->title=textOf(title);return Ok;}
int32_t fd_SetOkButtonLabel(void*,const uint16_t*){return Ok;}
int32_t fd_SetFileNameLabel(void*,const uint16_t*){return Ok;}
int32_t fd_GetResult(void* self,void** item) {
    if(!item)return Pointer;
    *item=nullptr;
    auto d=dialog(self);
    if(d->result.empty())return Unexpected;
    *item=newItem(d->result);return Ok;
}
int32_t fd_AddPlace(void*,void*,uint32_t){return Ok;}
int32_t fd_SetDefaultExtension(void* self,const uint16_t* extension){dialog(self)->extension=textOf(extension);return Ok;}
int32_t fd_Close(void*,int32_t){return Ok;}
int32_t fd_SetClientGuid(void*,const void*){return Ok;}
int32_t fd_ClearClientData(void*){return Ok;}
// SIGDN_NORMALDISPLAY (0) and SIGDN_PARENTRELATIVE* give the name; the rest, the full path.
int32_t fd_GetDisplayName(void* self,uint32_t kind,uint16_t** name) {
    auto const& path=static_cast<Item*>(com(self))->path;
    if(kind==0||kind==0x80018001||kind==0x8001c001) {
        auto slash=path.find_last_of(u'\\');
        if(slash!=std::u16string::npos&&slash+1<path.size())return copyText(path.substr(slash+1),name);
    }
    return copyText(path,name);
}
// SFGAO_FOLDER and SFGAO_FILESYSTEM, as the item is.
int32_t fd_GetAttributes(void* self,uint32_t mask,uint32_t* attributes) {
    if(!attributes)return Pointer;
    auto host=hostPath(static_cast<Item*>(com(self))->path);struct stat info;
    uint32_t all=0x40000000;
    if(!host.empty()&&stat(host.c_str(),&info)==0&&S_ISDIR(info.st_mode))all|=0x20000000|0x80000000;
    *attributes=all&mask;
    return *attributes==mask?Ok:1;   // S_FALSE when some asked for are not set
}

int32_t createFileDialog(const void* id,const void* want,void** out,bool& known) {
    known=same(id,OpenDialogClass)||same(id,SaveDialogClass);
    if(!known)return 0;
    if(!out)return Pointer;
    *out=nullptr;
    auto d=new Dialog;d->vtable=guestFileDialogVtable;d->save=same(id,SaveDialogClass);
    int32_t result=fd_QueryInterface(d,want,out);
    fd_Release(d);
    return result;
}
}
// The path need not exist on Windows only for some bind contexts; Azimuth
// passes the folder it last used, which may be on a drive since removed.
extern "C" int32_t win_SHCreateItemFromParsingName(const uint16_t* path,void*,const void* id,void** out) {
    if(!out)return Pointer;
    *out=nullptr;
    if(!path||!*path)return InvalidArgument;
    if(!same(id,ShellItemId)&&!same(id,UnknownId))return NoInterface;
    auto full=fullPath(textOf(path));
    auto host=hostPath(full);struct stat info;
    if(host.empty()||stat(host.c_str(),&info))return FileNotFound;
    *out=newItem(full);return Ok;
}
