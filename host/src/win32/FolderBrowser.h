#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace azimuth::gfx {class Font;}
// A chooser for the controller: what a Windows file dialog's Show does on the
// console (FileDialog.cpp). Paths are Windows paths on the host's drives (E:
// and the storage drives of Storage.cpp); the top level lists those drives.
namespace azimuth::win32 {
class FolderBrowser {
public:
    enum class Mode {Folder,Open,Save};
    enum class Key {Up,Down,PageUp,PageDown,Enter,Back,Choose,Cancel,Refresh};
    struct Entry {std::u16string path,label;bool folder=false,game=false;};
    struct View {
        std::u16string title,location,fileName,status;
        std::vector<Entry> entries;
        size_t cursor=0,first=0;
        Mode mode=Mode::Folder;
        bool storage=false;
    };
    // patterns: "*.png" and the like, for Open and Save; start: where to begin ("" for the drives).
    FolderBrowser(Mode mode,std::u16string title,const std::u16string& start,std::vector<std::u16string> patterns,std::u16string fileName);
    void press(Key key);
    bool done() const{return done_;}
    bool chosen() const{return chosen_;}
    const std::u16string& result() const{return result_;}
    const std::u16string& location() const{return location_;}
    View view(size_t rows) const;
private:
    bool open(const std::u16string& location,const std::u16string& select=u"");
    std::u16string label(const std::u16string& path) const;
    Mode mode_;
    std::u16string title_,fileName_,location_,result_,status_;
    std::vector<std::u16string> patterns_;
    std::vector<Entry> entries_;
    size_t cursor_=0;
    bool done_=false,chosen_=false;
};
// The one browser on screen. runBrowser shows it until it is done (false,
// at once, when nothing can show it); the controller and the overlay reach it
// meanwhile.
bool runBrowser(FolderBrowser& browser);
bool browserActive();
void browserPress(FolderBrowser::Key key);
// The active browser in B,G,R,X pixels, when it changed since `serial`.
bool drawActiveBrowser(std::vector<uint32_t>& pixels,int width,int height,uint64_t& serial);
// The launcher's own face, Montserrat from the engine's data\bin\fonts (its
// DirectWrite text), else the GDI face; null when none is found.
std::shared_ptr<gfx::Font> browserFont(bool bold);
// Rows of entries a picture of this height shows.
size_t browserRows(int height);
void drawBrowser(const FolderBrowser::View& view,const gfx::Font* regular,const gfx::Font* bold,std::vector<uint32_t>& pixels,int width,int height);
// The overlay (gpu/Vulkan.cpp) has a swap chain to draw a browser on; and
// presents the browser itself when the engine has stopped presenting.
bool overlayCanShowBrowser();
void overlayPresentBrowser();
}
