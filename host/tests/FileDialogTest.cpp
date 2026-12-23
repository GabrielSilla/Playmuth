// The common file dialog (FileDialog.cpp) through its Windows vtables, as
// Azimuth calls it, and the controller's browser behind it (FolderBrowser.cpp)
// over fake storage roots; then a picture of the browser for a look by eye:
// FileDialogTest [font.ttf] [bold.ttf] (build/linux/browser.png).
#include "../src/Teb.h"
#include "../src/gfx/Font.h"
#include "../src/gfx/Png.h"
#include "../src/win32/FolderBrowser.h"
#include "../src/win32/Win32.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#define EXPORT(dll,name,ret,params,args) extern "C" ret win_##name params;
#include "../src/win32/exports.inc"
#undef EXPORT
namespace azimuth::win32 {
void log(const std::string& text){std::printf("log: %s\n",text.c_str());}
void stopGuest(const std::string& reason){std::printf("STOP: %s\n",reason.c_str());std::exit(2);}
}

namespace {
namespace w32=azimuth::win32;
using Browser=w32::FolderBrowser;using Key=Browser::Key;
int failures=0;
void check(bool ok,const std::string& what){std::printf("%s %s\n",ok?"ok  ":"FALHOU",what.c_str());if(!ok)++failures;}
std::string u8(const std::u16string& s){return w32::utf8(reinterpret_cast<const uint16_t*>(s.data()),s.size());}
const uint16_t* w(const char16_t* s){return reinterpret_cast<const uint16_t*>(s);}
bool select(Browser& b,const std::u16string& label) {
    auto all=b.view(1000);
    for(size_t n=0;n<all.entries.size();++n)if(all.entries[n].label==label) {
        while(b.view(1000).cursor>n)b.press(Key::Up);
        while(b.view(1000).cursor<n)b.press(Key::Down);
        return true;
    }
    return false;
}
// Windows x64 calls into the vtables.
using Fn=void*;
template<class R,class... A>R call(void* object,unsigned slot,A... args) {
    auto vtable=*static_cast<void* const* const*>(object);
    return reinterpret_cast<R(__attribute__((ms_abi))*)(void*,A...)>(vtable[slot])(object,args...);
}
const uint8_t OpenClass[16]={0x9c,0x5a,0x1c,0xdc,0x8a,0xe8,0xde,0x4d,0xa5,0xa1,0x60,0xf8,0x2a,0x20,0xae,0xf7};
const uint8_t FileDialogId[16]={0x36,0x51,0xf8,0x42,0x7e,0xdb,0x9c,0x43,0x85,0xf1,0xe4,0x07,0x5d,0x13,0x5f,0xc8};
const uint8_t ShellItemId[16]={0x1e,0x6d,0x82,0x43,0x18,0xe7,0xee,0x42,0xbc,0x55,0xa1,0xe2,0x61,0xc3,0x7b,0xfe};
void choose(const char* line){setenv("PLAYMUTH_TEST_CHOICE",line,1);}
}

int main(int argc,char** argv) {
    azimuth::ProcessBlock processBlock(0);
    azimuth::ThreadBlock thread(processBlock,nullptr,nullptr,256);
    if(thread.enter()){std::fprintf(stderr,"gs nao configurado\n");return 1;}
    namespace fs=std::filesystem;
    char temp[]="/tmp/azimuth-dialog-test-XXXXXX";
    if(!mkdtemp(temp))return 1;
    const std::string root=temp;
    const auto fonts=fs::path(root)/"data/azimuth-ps5/data/bin/fonts";
    fs::create_directories(fonts);
    // Exercise the runtime font lookup with freely available stand-ins.
    const char* regularPath=argc>2?argv[1]:"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
    const char* boldPath=argc>2?argv[2]:"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf";
    fs::copy_file(regularPath,fonts/"Montserrat-500.ttf");
    fs::copy_file(boldPath,fonts/"Montserrat-700.ttf");
    fs::create_directories(root+"/mnt/ext0/Games/FH3/Mount");
    fs::create_directories(root+"/mnt/ext0/Games/Empty");
    fs::create_directories(root+"/mnt/usb1/Pictures");
    std::ofstream(root+"/mnt/ext0/Games/FH3/Mount/AppxManifest.xml");
    std::ofstream(root+"/mnt/usb1/Pictures/car.png");
    std::ofstream(root+"/mnt/usb1/Pictures/notes.txt");
    auto drives=w32::storageDrives(root);
    std::vector<w32::Mount> mounts{{u"E:\\PC\\FH2",root+"/data/azimuth-ps5"}};
    for(auto const& d:drives)mounts.push_back({std::u16string(1,d.letter)+u":",d.host});
    w32::Process process{0,0,u"E:\\PC\\FH2\\azimuth.exe","azimuth.exe",mounts,u"E:\\PC\\FH2",{}};
    process.drives=drives;w32::configure(process);
    const uint8_t musicId[]={0x71,0xd5,0xd8,0x4b,0x19,0x6d,0xd3,0x48,0xbe,0x97,0x42,0x22,0x20,0x08,0x0e,0x43};
    uint16_t* music=nullptr;
    check(!win_SHGetKnownFolderPath(musicId,0,nullptr,&music)&&music&&
          w32::hostPath(w32::fromGuest(music))==root+"/data/azimuth-ps5/music","FOLDERID_Music");
    win_CoTaskMemFree(music);
    uint16_t folder[32];
    check(win_ExpandEnvironmentStringsW(w(u"T:\\Music"),folder,32)==9&&
          w32::hostPath(w32::fromGuest(folder))==root+"/mnt/usb1/Music","USB music folder");

    // The browser: it opens on internal storage's azimuth-ps5; a drive opens at
    // its azimuth-ps5 when it has one, else at its root.
    Browser b(Browser::Mode::Folder,u"The game folder, the one holding Mount",u"",{},u"");
    check(b.location()==u"D:\\azimuth-ps5","sem pasta pedida comeca em D:\\azimuth-ps5");
    Browser e(Browser::Mode::Folder,u"",u"E:\\PC\\FH2",{},u"");
    check(e.location()==u"D:\\azimuth-ps5","E:\\PC\\FH2 aparece como D:\\azimuth-ps5, na unidade em que esta");
    b.press(Key::Back);
    check(b.location()==u"D:\\","Circulo sobe para a raiz de D:");
    b.press(Key::Back);
    auto top=b.view(20);
    check(top.entries.size()==3&&top.entries[0].label==u"Internal storage (D:)"&&top.entries[0].path==u"D:\\azimuth-ps5"&&
          top.entries[1].label==u"Extended storage 1 (F:)"&&top.entries[1].path==u"F:\\"&&top.entries[2].label==u"USB 2 (T:)","topo: as unidades presentes, a interna primeiro");
    check(select(b,u"Extended storage 1 (F:)"),"F: selecionavel");
    b.press(Key::Enter);b.press(Key::Enter);
    auto games=b.view(20);
    check(b.location()==u"F:\\Games"&&games.entries.size()==2&&games.entries[1].label==u"FH3"&&games.entries[1].game&&!games.entries[0].game,
          "F:\\Games lista Empty e FH3, FH3 marcada como jogo (Mount\\AppxManifest.xml)");
    check(games.location==u"Extended storage 1 (F:) \\Games","local mostrado com o nome da unidade");
    select(b,u"FH3");b.press(Key::Enter);
    check(b.location()==u"F:\\Games\\FH3","Cruz entra na pasta");
    b.press(Key::Back);
    check(b.location()==u"F:\\Games"&&b.view(20).cursor==1,"Circulo volta e mantem a pasta de onde veio selecionada");
    b.press(Key::Back);b.press(Key::Back);
    check(b.location().empty(),"de F:\\ Circulo volta ao topo");
    select(b,u"USB 2 (T:)");b.press(Key::Enter);
    auto usb=b.view(20);
    check(usb.entries.size()==1&&usb.entries[0].label==u"Pictures","USB sem azimuth-ps5 abre na raiz");
    b.press(Key::Enter);
    auto both=b.view(20);
    check(both.entries.size()==2&&!both.entries[0].folder,"modo pasta tambem mostra os arquivos");
    b.press(Key::Enter);
    check(!b.done(),"Cruz num arquivo, no modo pasta, nao escolhe");
    b.press(Key::Choose);
    check(b.done()&&b.chosen()&&b.result()==u"T:\\Pictures","Quadrado escolhe a pasta atual");
    Browser c(Browser::Mode::Folder,u"",u"F:\\Games",{},u"");
    check(c.location()==u"F:\\Games","comeca na pasta pedida");
    c.press(Key::Cancel);
    check(c.done()&&!c.chosen(),"Options cancela");
    Browser missing(Browser::Mode::Folder,u"",u"G:\\Old\\FH2",{},u"");
    check(missing.location()==u"D:\\azimuth-ps5","pasta numa unidade ausente comeca em D:\\azimuth-ps5");
    Browser pictures(Browser::Mode::Open,u"",u"T:\\Pictures",{u"*.png",u"*.jpg"},u"");
    auto files=pictures.view(20);
    check(files.entries.size()==1&&files.entries[0].label==u"car.png","modo arquivo: so os tipos pedidos");
    pictures.press(Key::Enter);
    check(pictures.chosen()&&pictures.result()==u"T:\\Pictures\\car.png","Cruz escolhe o arquivo");
    Browser save(Browser::Mode::Save,u"",u"T:\\Pictures",{u"*.jpg"},u"livery");
    save.press(Key::Choose);
    check(save.chosen()&&save.result()==u"T:\\Pictures\\livery","salvar: pasta atual com o nome dado");

    // The dialog through its vtables, in the order Azimuth calls it.
    void* dialog=nullptr;
    check(win_CoCreateInstance(OpenClass,nullptr,1,FileDialogId,&dialog)==0&&dialog,"CoCreateInstance(CLSID_FileOpenDialog, IID_IFileDialog)");
    check(call<int32_t>(dialog,9,uint32_t(0x2000868))==0,"SetOptions(FOS_PICKFOLDERS...)");
    check(call<int32_t>(dialog,17,w(u"The game folder, the one holding Mount"))==0&&call<int32_t>(dialog,18,w(u"Choose"))==0,"SetTitle e SetOkButtonLabel");
    void* start=nullptr;
    check(win_SHCreateItemFromParsingName(w(u"D:\\azimuth-ps5"),nullptr,ShellItemId,&start)==0&&start,"SHCreateItemFromParsingName de uma pasta existente");
    void* gone=nullptr;
    check(win_SHCreateItemFromParsingName(w(u"G:\\Old"),nullptr,ShellItemId,&gone)==int32_t(0x80070002)&&!gone,"SHCreateItemFromParsingName numa unidade ausente falha");
    check(call<int32_t>(dialog,12,start)==0,"SetFolder");
    call<uint32_t>(start,2);
    choose("F:\\Games\\FH3");
    check(call<int32_t>(dialog,3,static_cast<void*>(nullptr))==0,"Show com dialog-choice");
    void* item=nullptr;
    check(call<int32_t>(dialog,20,&item)==0&&item,"GetResult");
    uint16_t* name=nullptr;
    check(item&&call<int32_t>(item,5,uint32_t(0x80058000),&name)==0&&name&&u8(std::u16string(reinterpret_cast<char16_t*>(name)))=="F:\\Games\\FH3",
          "IShellItem::GetDisplayName(SIGDN_FILESYSPATH) da a pasta escolhida");
    uint32_t attributes=0;
    check(item&&call<int32_t>(item,6,uint32_t(0x20000000),&attributes)==0&&attributes==0x20000000,"GetAttributes: e pasta");
    win_CoTaskMemFree(name);if(item)call<uint32_t>(item,2);
    choose("cancel");
    check(call<int32_t>(dialog,3,static_cast<void*>(nullptr))==int32_t(0x800704c7),"Show cancelado da HRESULT_FROM_WIN32(ERROR_CANCELLED)");
    unsetenv("PLAYMUTH_TEST_CHOICE");
    check(call<int32_t>(dialog,3,static_cast<void*>(nullptr))==int32_t(0x80004005),"Show sem tela nem dialog-choice falha sem travar");
    check(call<uint32_t>(dialog,2)==0,"Release libera o dialogo");

    // A picture of the browser at 1080 lines.
    auto font=w32::browserFont(false),bold=w32::browserFont(true);
    check(font&&bold,"fontes do navegador: Montserrat de E:\\PC\\FH2\\data\\bin\\fonts");
    Browser shot(Browser::Mode::Folder,u"The game folder, the one holding Mount",u"F:\\Games",{},u"");
    shot.press(Key::Down);
    std::vector<uint32_t> pixels;
    w32::drawBrowser(shot.view(w32::browserRows(1080)),font.get(),bold.get(),pixels,1920,1080);
    check(pixels.size()==size_t(1920)*1080&&azimuth::gfx::savePng("build/linux/browser.png",pixels,1920,1080),"imagem do navegador gravada");
    fs::remove_all(root);
    if(failures){std::printf("%d falha(s)\n",failures);return 1;}
    std::printf("OK: file dialog vtables, folder and file browsing, drives, cancel, no-screen failure, picture\n");
    return 0;
}
