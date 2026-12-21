// The controller's file and folder chooser (FolderBrowser.h), its session and
// its picture. Listings are read once per visit, never recursively: a folder
// on a USB drive may hold thousands of names.
#include "FolderBrowser.h"
#include "pm_icons.h"
#include <numeric>
#include "Win32.h"
#include "../gfx/Font.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <sys/stat.h>

namespace azimuth::win32 {
std::shared_ptr<gfx::Font> uiFont(bool bold);   // Gdi.cpp
namespace {
char16_t upper(char16_t c){return c>=u'a'&&c<=u'z'?char16_t(c-32):c;}
bool lessText(const std::u16string& a,const std::u16string& b) {
    return std::lexicographical_compare(a.begin(),a.end(),b.begin(),b.end(),[](char16_t x,char16_t y){return upper(x)<upper(y);});
}
bool matches(const char16_t* mask,const char16_t* name) {
    if(!*mask)return !*name;
    if(*mask==u'*'){for(;;++name){if(matches(mask+1,name))return true;if(!*name)return false;}}
    if(!*name)return false;
    return (*mask==u'?'||upper(*mask)==upper(*name))&&matches(mask+1,name+1);
}
std::u16string child(const std::u16string& folder,const std::u16string& name){return folder.back()==u'\\'?folder+name:folder+u"\\"+name;}
bool isRoot(const std::u16string& path){return path.size()==3&&path[1]==u':';}
// "E:\PC\FH2": the Azimuth folder, the top of what E: shows.
const std::u16string& azimuthFolder(){static const std::u16string folder=u"E:\\PC\\FH2";return folder;}
bool hostIsFolder(const std::u16string& path) {
    auto host=hostPath(path);struct stat info;
    return !host.empty()&&stat(host.c_str(),&info)==0&&S_ISDIR(info.st_mode);
}
// The same folder named on its storage drive (E:\PC\FH2\x -> D:\azimuth-ps5\x
// when the engine is in /data/azimuth-ps5); unchanged when on none.
std::u16string onDrive(const std::u16string& path) {
    auto host=hostPath(path);
    if(host.empty())return path;
    for(auto const& d:process().drives) {
        if(host.compare(0,d.host.size(),d.host)||(host.size()>d.host.size()&&host[d.host.size()]!='/'))continue;
        auto rest=utf16(host.substr(d.host.size()));
        for(auto& c:rest)if(c==u'/')c=u'\\';
        return std::u16string(1,d.letter)+u":"+(rest.empty()?u"\\":rest);
    }
    return path;
}
// Where a drive opens: its azimuth-ps5 folder when it has one, else its root.
std::u16string driveHome(char16_t letter) {
    std::u16string root=std::u16string(1,letter)+u":\\",home=root+u"azimuth-ps5";
    return hostIsFolder(home)?home:root;
}
}

FolderBrowser::FolderBrowser(Mode mode,std::u16string title,const std::u16string& start,std::vector<std::u16string> patterns,std::u16string fileName)
    :mode_(mode),title_(std::move(title)),fileName_(std::move(fileName)),patterns_(std::move(patterns)) {
    if(title_.empty())title_=mode==Mode::Folder?u"Choose a folder":u"Choose a file";
    auto first=start.empty()?std::u16string():onDrive(fullPath(start));
    if(first.empty()||!open(first)) {
        auto internal=driveOf(u'D');
        if(!internal||!driveReady(*internal)||!open(driveHome(u'D')))open(u"");
    }
}
std::u16string FolderBrowser::label(const std::u16string& path) const {
    if(path.empty())return u"Storage";
    auto top=path.substr(0,azimuthFolder().size());
    if(path.size()>=top.size()&&std::equal(top.begin(),top.end(),azimuthFolder().begin(),[](char16_t a,char16_t b){return upper(a)==upper(b);}))
        return u"Azimuth folder"+path.substr(top.size());
    if(auto drive=driveOf(path[0]))return utf16(drive->label)+u" ("+path.substr(0,2)+u")"+(path.size()>3?u" "+path.substr(2):u"");
    return path;
}
bool FolderBrowser::open(const std::u16string& location,const std::u16string& select) {
    std::vector<Entry> entries;
    if(location.empty()) {
        for(auto const& d:process().drives)
            if(driveReady(d))entries.push_back({driveHome(d.letter),utf16(d.label)+u" ("+std::u16string(1,d.letter)+u":)",true,false});
        status_=entries.empty()?u"No storage found. Connect a drive and refresh.":u"";
    }else {
        auto host=hostPath(location);
        std::vector<std::string> names;int error=0;
        if(host.empty()||!listFolder(host,names,error)) {
            status_=u"This folder can't be opened (error "+utf16(std::to_string(error))+u").";
            return false;
        }
        for(auto const& name8:names) {
            if(name8=="."||name8=="..")continue;
            struct stat info;
            if(stat((host+"/"+name8).c_str(),&info))continue;
            auto name=utf16(name8);auto path=child(location,name);
            if(S_ISDIR(info.st_mode)) {
                auto manifest=hostPath(child(child(path,u"Mount"),u"AppxManifest.xml"));
                struct stat m;bool game=!manifest.empty()&&stat(manifest.c_str(),&m)==0;
                entries.push_back({path,name,true,game});
            }else {
                bool wanted=patterns_.empty()||mode_==Mode::Folder;
                for(auto const& p:patterns_)if(matches(p.c_str(),name.c_str()))wanted=true;
                if(wanted)entries.push_back({path,name,false,false});
            }
        }
        std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b){return a.folder!=b.folder?a.folder:lessText(a.label,b.label);});
        status_=entries.empty()?u"This folder is empty.":u"";
    }
    log("Navegador de arquivos: "+utf8(reinterpret_cast<const uint16_t*>(location.data()),location.size())+" ("+std::to_string(entries.size())+" itens)");
    location_=location;entries_=std::move(entries);cursor_=0;
    for(size_t n=0;n<entries_.size();++n)if(!select.empty()&&entries_[n].path==select)cursor_=n;
    return true;
}
void FolderBrowser::press(Key key) {
    if(done_)return;
    size_t count=entries_.size();
    switch(key) {
    case Key::Up:if(cursor_>0)--cursor_;break;
    case Key::Down:if(cursor_+1<count)++cursor_;break;
    case Key::PageUp:cursor_=cursor_>10?cursor_-10:0;break;
    case Key::PageDown:if(count)cursor_=std::min(cursor_+10,count-1);break;
    case Key::Refresh:{auto here=location_;auto at=count?entries_[cursor_].path:u"";if(!open(here,at))open(u"");break;}
    case Key::Enter:
        if(!count)break;
        if(entries_[cursor_].folder){open(entries_[cursor_].path);break;}
        if(mode_!=Mode::Folder){result_=entries_[cursor_].path;chosen_=done_=true;}
        break;
    case Key::Back: {
        if(location_.empty()){done_=true;break;}
        std::u16string parent;
        if(!isRoot(location_)) {
            parent=location_.substr(0,location_.find_last_of(u'\\'));
            if(parent.size()==2)parent+=u"\\";
        }
        auto from=location_;
        if(!open(parent,from))open(u"");
        break;
    }
    case Key::Choose:
        if(location_.empty())break;
        if(mode_==Mode::Folder){result_=location_;chosen_=done_=true;}
        else if(mode_==Mode::Save&&!fileName_.empty()){result_=child(location_,fileName_);chosen_=done_=true;}
        else if(count&&!entries_[cursor_].folder){result_=entries_[cursor_].path;chosen_=done_=true;}
        break;
    case Key::Cancel:done_=true;break;
    }
}
FolderBrowser::View FolderBrowser::view(size_t rows) const {
    View v;v.title=title_;v.location=label(location_);v.status=status_;v.cursor=cursor_;
    if(rows&&cursor_>=rows)v.first=cursor_-rows+1;
    for(size_t n=v.first;n<entries_.size()&&n<v.first+rows;++n)v.entries.push_back(entries_[n]);
    v.mode=mode_;
    v.storage=location_.empty();
    v.fileName=fileName_;
    return v;
}

// ---- The session ------------------------------------------------------------
namespace {
std::mutex sessionLock;
std::condition_variable sessionChanged;
FolderBrowser* active=nullptr;
uint64_t sessionSerial=0;
std::shared_ptr<gfx::Font> regularFont,boldFont;
}
std::shared_ptr<gfx::Font> browserFont(bool bold) {
    auto host=hostPath(bold?u"E:\\PC\\FH2\\data\\bin\\fonts\\Montserrat-700.ttf":u"E:\\PC\\FH2\\data\\bin\\fonts\\Montserrat-500.ttf");
    std::shared_ptr<gfx::Font> font=host.empty()?nullptr:gfx::Font::load(host);
    if(!font)font=uiFont(bold);
    static bool said[2];
    if(!said[bold]){said[bold]=true;log(std::string("Navegador de arquivos: fonte ")+(bold?"negrito ":"")+(font?"carregada":"nao encontrada")+(host.empty()?"":" ("+host+")"));}
    return font;
}
bool runBrowser(FolderBrowser& browser) {
    if(!overlayCanShowBrowser())return false;
    static auto regular=browserFont(false),bold=browserFont(true);
    std::unique_lock<std::mutex> guard(sessionLock);
    if(active)return false;
    regularFont=regular;boldFont=bold?bold:regular;
    active=&browser;++sessionSerial;
    // The launcher waits for the dialog and presents nothing meanwhile: the
    // overlay presents the browser itself until the choice is made.
    while(!browser.done()) {
        sessionChanged.wait_for(guard,std::chrono::milliseconds(33));
        if(browser.done())break;
        guard.unlock();overlayPresentBrowser();guard.lock();
    }
    active=nullptr;++sessionSerial;
    return true;
}
bool browserActive(){std::lock_guard<std::mutex> guard(sessionLock);return active!=nullptr;}
void browserPress(FolderBrowser::Key key) {
    std::lock_guard<std::mutex> guard(sessionLock);
    if(!active)return;
    active->press(key);++sessionSerial;
    sessionChanged.notify_all();
}
size_t browserRows(int){return 11;}
bool drawActiveBrowser(std::vector<uint32_t>& pixels,int width,int height,uint64_t& serial) {
    FolderBrowser::View view;std::shared_ptr<gfx::Font> regular,bold;
    {
        std::lock_guard<std::mutex> guard(sessionLock);
        if(!active||serial==sessionSerial)return false;
        serial=sessionSerial;view=active->view(browserRows(height));regular=regularFont;bold=boldFont;
    }
    drawBrowser(view,regular.get(),bold.get(),pixels,width,height);
    return true;
}
// ---- The picture ------------------------------------------------------------
namespace {
constexpr uint32_t White=0xeeeef2,Muted=0xacafbb,Ink=0x161820,Selection=0xe5e7ed;

// Both glyphs and the controller artwork are coverage masks over BGRX pixels.
void blend(uint32_t& pixel,uint32_t color,int alpha) {
    uint32_t result=0;
    for(int shift=0;shift<24;shift+=8) {
        int from=(pixel>>shift)&255,to=(color>>shift)&255;
        result|=uint32_t((from*(255-alpha)+to*alpha+127)/255)<<shift;
    }
    pixel=result;
}
struct Canvas {
    std::vector<uint32_t>& pixels;
    int width,height;
    void row(int left,int right,int y,int h,int radius,uint32_t color) {
        for(int i=0;i<h;++i) {
            int dy=std::max(0,radius-1-std::min(i,h-1-i));
            int inset=radius-int(std::lround(std::sqrt(radius*radius-dy*dy)));
            auto start=pixels.begin()+size_t(y+i)*width;
            std::fill(start+left+inset,start+right-inset,color);
        }
    }
    void icon(PMIcon id,int x,int center,int size,uint32_t color) {
        const auto mask=pm_icons[id];
        for(int j=0;j<size;++j) {
            int y=center-size/2+j;
            if(y<0||y>=height)continue;
            float sy=std::clamp((j+0.5f)*32/size-0.5f,0.f,31.f);
            auto top=mask+int(sy)*32,bottom=mask+std::min(31,int(sy)+1)*32;
            float fy=sy-int(sy);
            for(int i=0;i<size&&x+i<width;++i) {
                float sx=std::clamp((i+0.5f)*32/size-0.5f,0.f,31.f);
                int a=int(sx),b=std::min(31,a+1);
                float fx=sx-a;
                float value=(top[a]*(1-fx)+top[b]*fx)*(1-fy)+(bottom[a]*(1-fx)+bottom[b]*fx)*fy;
                blend(pixels[size_t(y)*width+x+i],color,int(value+0.5f));
            }
        }
    }
    int label(const gfx::Font* font,std::u16string line,int em,int x,int center,int right,uint32_t color,bool keepEnd=false) {
        if(!font||line.empty()||right<=x)return x;
        auto size=font->size(-em);
        auto advances=font->advances(line,size);
        int length=std::accumulate(advances.begin(),advances.end(),0);
        int available=right-x;
        if(length>available) {
            length+=font->advances(u"…",size).front();
            size_t count=0;
            while(count<line.size()&&length>available) {
                length-=advances[keepEnd?count:line.size()-1-count];
                ++count;
            }
            line=keepEnd?u"…"+line.substr(count):line.substr(0,line.size()-count)+u"…";
        }
        int w=std::min(available,length+em/2),y=center-size.cell/2;
        std::vector<float> coverage(size_t(w)*size.cell);
        font->rasterize(line,size,0,float(size.ascent),coverage,w,size.cell);
        for(int r=0;r<size.cell&&y+r<height;++r) {
            if(y+r<0)continue;
            for(int c=0;c<w;++c) {
                float a=coverage[size_t(r)*w+c];
                if(a>0)blend(pixels[size_t(y+r)*width+x+c],color,int(std::min(a,1.f)*255+0.5f));
            }
        }
        return x+length;
    }
};
}
void drawBrowser(const FolderBrowser::View& v,const gfx::Font* regular,const gfx::Font* bold,std::vector<uint32_t>& p,int width,int height) {
    if(width<=0||height<=0)return;
    p.assign(size_t(width)*height,0x101116);
    // Scale the 1080p layout as a unit so all prompts fit on narrower displays.
    float scale=std::min(width/1920.f,height/1080.f);
    if(scale<0.1f)return;
    auto px=[scale](int value){return int(std::lround(value*scale));};
    Canvas canvas{p,width,height};
    int left=(width-px(1612))/2,right=width-left;
    canvas.label(bold,v.storage?u"Storage":v.title,px(48),left,px(95),right,White);
    canvas.label(regular,v.storage?u"Choose a drive":v.location,px(29),left,px(165),right,Muted,true);
    for(size_t n=0;n<v.entries.size()&&n<browserRows(height);++n) {
        auto const& entry=v.entries[n];
        bool selected=v.first+n==v.cursor;
        int center=px(242+int(n)*62);
        if(selected)canvas.row(left,right,center-px(30),2*px(30),px(10),Selection);
        auto color=selected?Ink:entry.folder?White:Muted;
        auto symbol=v.storage?PM_ICON_DRIVE:entry.folder?PM_ICON_FOLDER:PM_ICON_FILE;
        canvas.icon(symbol,left+px(22),center,px(34),color);
        canvas.label(regular,entry.label,px(28),left+px(76),center,right-px(entry.game?240:64),color);
        if(entry.game)canvas.label(regular,u"Game folder",px(23),right-px(218),center,right-px(50),selected?Ink:Muted);
        if(entry.folder)canvas.label(regular,u"›",px(32),right-px(38),center,right,color);
    }
    if(!v.status.empty())canvas.label(regular,v.status,px(25),left,px(v.entries.empty()?248:922),right,White);
    canvas.row(left,right,px(952),std::max(1,px(2)),0,0x41424b);
    int x=left;
    auto hint=[&](PMIcon symbol,const std::u16string& action,int limit=400) {
        canvas.icon(symbol,x,px(1008),px(38),White);
        x=canvas.label(regular,action,px(25),x+px(49),px(1008),std::min(right,x+px(limit)),White)+px(54);
    };
    if(v.storage) {
        if(v.entries.empty())hint(PM_ICON_TRIANGLE,u"Refresh");
        else hint(PM_ICON_CROSS,u"Open");
        hint(PM_ICON_CIRCLE,u"Cancel");
        return;
    }
    if(v.mode==FolderBrowser::Mode::Folder)hint(PM_ICON_SQUARE,u"Use this folder");
    if(v.mode==FolderBrowser::Mode::Save&&!v.fileName.empty())hint(PM_ICON_SQUARE,u"Save here as "+v.fileName,800);
    hint(PM_ICON_CROSS,v.mode==FolderBrowser::Mode::Open?u"Open or choose":u"Open");
    hint(PM_ICON_CIRCLE,u"Back");
    if(v.mode!=FolderBrowser::Mode::Save)hint(PM_ICON_TRIANGLE,u"Refresh");
    hint(PM_ICON_OPTIONS,u"Cancel");
}
}
