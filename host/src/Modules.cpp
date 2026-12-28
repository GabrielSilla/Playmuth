#include "Modules.h"
#include "Image.h"
#include "Platform.h"
#include "Sha256.h"
#include "guest_abi.h"
#include "win32/Win32.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <fcntl.h>
#include <sys/stat.h>
#include <cerrno>
#include <unistd.h>
#include <unordered_map>
#include <vector>

namespace azimuth {
namespace {
using win32::log;
constexpr uint32_t DllProcessAttach=1,DllThreadAttach=2,DllThreadDetach=3;
// The DLLs the host loads from files; every other library is the host's own.
// azimuth-tls is the engine's own: a DLL with static TLS and a TLS callback,
// which the engine loads from its data\bin when the game starts to check that
// the loader gives modules static TLS as Windows does.
// msvcr110 and msvcp110 (Visual C++ 2012's runtime, also in data\bin) are
// what the engine calls its desktop dependencies, loaded as the game starts.
const char* const Loadable[]={"d3d12","d3d12core","azimuth-tls","msvcr110","msvcp110",
                              "azimuth-tls-1","azimuth-tls-2","vcruntime140","vcruntime140_1","msvcp140","concrt140",
                              "sehtest",   // the exception dispatch check (tests/seh), only where it was copied
                              "avutil-60","avcodec-62"};   // FFmpeg, which the engine loads for SHAPE's audio (title 1.03)

std::vector<std::string> searchDirectories() {
    std::vector<std::string> list;
#if defined(__linux__)
    // AZIMUTH_DLL_DIR: directories separated by ':' (the Linux checks).
    if(const char* value=std::getenv("AZIMUTH_DLL_DIR")) {
        std::string all=value;size_t at=0;
        while(at<=all.size()){auto end=all.find(':',at);if(end==std::string::npos)end=all.size();if(end>at)list.push_back(all.substr(at,end-at));at=end+1;}
    }
    list.push_back("dll");
#else
    // vkd3d-proton ships in the title's own folder (dll/, title 1.27), then
    // the project's folder in /data; never another program's install.
    list.push_back("/app0/dll");
    list.push_back("/system_ex/app/FAKE78002/dll");
    list.push_back("/data/homebrew/FAKE78002/dll");
    list.push_back("/data/azimuth-ps5/dll");
#endif
    // Then the engine's own DLL folder, data\bin next to azimuth.exe.
    for(auto const& m:win32::process().mounts)if(m.guest==u"E:\\PC\\FH2")list.push_back(m.host+"/data/bin");
    return list;
}

struct Module {
    std::string name,path;
    std::unique_ptr<PeImage> parsed;
    std::unique_ptr<Image> image;
    uint32_t firstSlot=0,tlsIndex=0;
    std::vector<void*> tlsCallbacks;
    uint32_t exportStart=0,exportEnd=0,ordinalBase=0;
    std::vector<uint32_t> functions;
    std::unordered_map<std::string,uint32_t> names;   // name -> index into functions
    bool initialized=false;
};
// The loader lock: held while a module loads and while DllMain and the TLS
// callbacks run, as on Windows (a DllMain may load another module).
std::recursive_mutex loaderLock;
std::vector<std::unique_ptr<Module>> modules;
std::unordered_map<ThreadBlock*,std::vector<std::unique_ptr<uint8_t[]>>> threadBlocks;
uint32_t nextSlot=ModuleImportSlots;
uint32_t nextTlsIndex=1;

std::string hex(uint64_t value){char text[24];std::snprintf(text,sizeof text,"0x%llx",(unsigned long long)value);return text;}
std::string baseName(std::string name) {
    for(auto& c:name)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    auto slash=name.find_last_of("\\/");if(slash!=std::string::npos)name=name.substr(slash+1);
    if(name.size()>4&&name.compare(name.size()-4,4,".dll")==0)name.resize(name.size()-4);
    return name;
}
// The host library name an import refers to, as listed in exports.inc.
std::string hostLibrary(std::string name) {
    name=baseName(name);
    if(name.rfind("api-ms-win-core-winrt-",0)==0)name="combase";
    else if(name.rfind("api-ms-win-core-",0)==0)name="kernel32";
    if(name.rfind("api-ms-win-crt-",0)==0)name="msvcrt";   // the Universal CRT (FFmpeg's DLLs)
    if(name=="ucrtbase")name="msvcrt";   // and its own DLL (Forza Horizon 3)
    for(auto& c:name)if(c=='-')c='_';
    return name;
}
const void* hostExport(const std::string& library,const char* symbol) {
    for(auto e=guestExports;e->name;++e)
        if(hostLibrary(e->library)==library&&!std::strcmp(e->name,symbol))return e->address;
    return nullptr;
}
bool loadable(const std::string& name) {
    for(auto l:Loadable)if(name==l)return true;
    return false;
}
Module* byName(const std::string& name) {
    for(auto& m:modules)if(m->name==name)return m.get();
    return nullptr;
}
Module* containing(uint64_t address) {
    for(auto& m:modules)if(m->image&&m->image->contains(address))return m.get();
    return nullptr;
}
uint32_t read32(const uint8_t* at){uint32_t value;std::memcpy(&value,at,4);return value;}
void parseExports(Module& m) {
    auto d=m.parsed->directories[0];
    if(!d.size)return;
    auto size=m.image->size();
    if(d.rva>size||d.size>size-d.rva||d.size<40)throw std::runtime_error("Diretorio de exports fora da imagem");
    auto base=reinterpret_cast<const uint8_t*>(m.image->base());
    auto dir=base+d.rva;
    m.exportStart=d.rva;m.exportEnd=d.rva+d.size;
    m.ordinalBase=read32(dir+16);
    uint32_t count=read32(dir+20),named=read32(dir+24),functions=read32(dir+28),names=read32(dir+32),ordinals=read32(dir+36);
    auto inside=[&](uint32_t rva,uint64_t length){return rva<=size&&length<=size-rva;};
    if(count>65536||named>count||!inside(functions,uint64_t(count)*4)||!inside(names,uint64_t(named)*4)||!inside(ordinals,uint64_t(named)*2))
        throw std::runtime_error("Tabela de exports invalida");
    for(uint32_t n=0;n<count;++n)m.functions.push_back(read32(base+functions+n*4));
    for(uint32_t n=0;n<named;++n) {
        uint32_t text=read32(base+names+n*4);uint16_t index;std::memcpy(&index,base+ordinals+n*2,2);
        if(!inside(text,1)||index>=count)throw std::runtime_error("Nome de export invalido");
        m.names.emplace(reinterpret_cast<const char*>(base+text),index);
    }
}
void* exportOf(Module& m,const char* name,int depth);
// A forwarder "library.symbol" (or "library.#ordinal").
void* forwarded(const std::string& target,int depth) {
    auto dot=target.find('.');
    if(dot==std::string::npos||depth>4)return nullptr;
    auto library=target.substr(0,dot),symbol=target.substr(dot+1);
    if(auto address=hostExport(hostLibrary(library),symbol.c_str()))return const_cast<void*>(address);
    auto name=baseName(library);
    if(!loadable(name))return nullptr;
    if(!byName(name)&&!loadModule(name))return nullptr;
    auto other=byName(name);
    if(symbol.size()>1&&symbol[0]=='#')
        return exportOf(*other,reinterpret_cast<const char*>(uintptr_t(std::strtoul(symbol.c_str()+1,nullptr,10))),depth+1);
    return exportOf(*other,symbol.c_str(),depth+1);
}
void* exportOf(Module& m,const char* name,int depth) {
    uint32_t index;
    if(reinterpret_cast<uintptr_t>(name)<0x10000) {
        auto ordinal=uint32_t(reinterpret_cast<uintptr_t>(name));
        if(ordinal<m.ordinalBase)return nullptr;
        index=ordinal-m.ordinalBase;
    }else {
        auto found=m.names.find(name);
        if(found==m.names.end())return nullptr;
        index=found->second;
    }
    if(index>=m.functions.size()||!m.functions[index])return nullptr;
    auto rva=m.functions[index];
    auto base=m.image->base();
    if(rva>=m.exportStart&&rva<m.exportEnd)return forwarded(reinterpret_cast<const char*>(base+rva),depth);
    return reinterpret_cast<void*>(base+rva);
}
// open/read, not fopen: fopen takes its FILE from the title's small malloc,
// which the game has filled by the time the engine loads FFmpeg (title 1.03).
Bytes readFile(const std::string& path) {
    int fd=open(path.c_str(),O_RDONLY|O_CLOEXEC);
    if(fd<0){int error=errno;log("Abrir "+path+" falhou (errno "+std::to_string(error)+")");if(error==EMFILE)win32::reportOpenDescriptors();return {};}
    struct stat st;
    if(fstat(fd,&st)||st.st_size<0){close(fd);return {};}
    Bytes bytes(size_t(st.st_size));
    size_t got=0;
    while(got<bytes.size()) {
        auto n=read(fd,bytes.data()+got,bytes.size()-got);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)break;
        got+=size_t(n);
    }
    close(fd);
    if(got!=bytes.size()){log("Leitura de "+path+" incompleta: "+std::to_string(got)+" de "+std::to_string(bytes.size())+" bytes");return {};}
    return bytes;
}
std::string sha256Hex(const uint8_t* data,size_t size) {
    auto digest=sha256(data,size);
    std::string text;char pair[3];
    for(auto b:digest){std::snprintf(pair,sizeof pair,"%02x",b);text+=pair;}
    return text;
}
// A new TLS block for `module` on `block`'s thread, with the template copied.
void giveTlsBlock(ThreadBlock& block,Module& m) {
    auto size=m.image->staticTlsSize();
    std::unique_ptr<uint8_t[]> memory(new uint8_t[size?size:16]());
    if(size)m.image->initializeStaticTls(memory.get(),size);
    block.setTlsSlot(m.tlsIndex,memory.get());
    threadBlocks[&block].push_back(std::move(memory));
}
// Which pages of a mapped module the kernel lets the host read and write,
// found without faulting: write(2) from a page fails with EFAULT when it is
// not readable, and read(2) into a page when it is not writable (the byte is
// put back). Logged per section, to compare with the protection requested.
void probePages(Module& m) {
    int zero=::open("/dev/zero",O_RDONLY),null=::open("/dev/null",O_WRONLY);
    if(zero<0||null<0){if(zero>=0)::close(zero);if(null>=0)::close(null);return;}
    for(auto const& s:m.parsed->sections) {
        auto extent=std::max(s.virtualSize,s.fileSize);
        std::string pages;
        for(uint64_t at=s.rva&~uint64_t(4095);at<uint64_t(s.rva)+extent;at+=4096) {
            auto page=reinterpret_cast<uint8_t*>(m.image->base()+at);
            bool readable=::write(null,page,1)==1;
            bool writable=false;
            if(readable) {
                uint8_t saved=*page;
                writable=::read(zero,page,1)==1;
                if(writable)*page=saved;
            }
            pages+=readable?(writable?"RW ":"R- "):"-- ";
        }
        log(m.name+".dll "+s.name+" rva "+hex(s.rva)+" ("+std::to_string(extent)+" bytes), caracteristicas "+hex(s.characteristics)+
            ", paginas legiveis/gravaveis pelo kernel: "+pages);
    }
    ::close(zero);::close(null);
}
void notifyModule(Module& m,uint32_t reason) {
    for(auto callback:m.tlsCallbacks)guestCallTlsCallback(callback,m.image->base(),reason);
    if(m.parsed->entryPoint)guestCallDllMain(m.image->entryAddress(),m.image->base(),reason,nullptr);
}
}

void* buildImportStubs(uint32_t firstSlot,size_t count) {
    size_t size=(count*ImportStubSize+4095)/4096*4096;
    if(!size)return nullptr;
    auto stubs=static_cast<uint8_t*>(platform::reserve(0,size));
    auto handler=reinterpret_cast<uint64_t>(guestMissingImportHandler());
    for(uint32_t n=0;n<count;++n) {
        uint32_t slot=firstSlot+n;
        auto p=stubs+n*ImportStubSize;std::memset(p,0xcc,ImportStubSize);
        p[0]=0xb9;std::memcpy(p+1,&slot,4);p[5]=0x48;p[6]=0xb8;std::memcpy(p+7,&handler,8);p[15]=0xff;p[16]=0xe0;
    }
    platform::protect(stubs,size,platform::Read|platform::Execute);
    return stubs;
}

// Platform plugins are pinned by normalized basename and file digest.
// The car archive plugin also uses its basename for generated assets.
static std::string pluginNameHash(const std::string& name) {
    return sha256Hex(reinterpret_cast<const uint8_t*>(name.data()),name.size());
}
static constexpr char CarPluginHash[]="f9f36e1745ec4a3db16e21a1c32721f613ded48d0f460f5200a219e8f2c6032a";
bool isGeneratedCarFolder(std::string folder) {
    for(auto& c:folder)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
    return pluginNameHash(folder)==CarPluginHash;
}

// The loader lock covers the module list and mapping, never the module's own
// code: a DLL's TLS callbacks and DllMain run without it, because a diagnostic
// stop inside them unwinds the thread with longjmp and would leave it held.
static uint64_t initializeModule(Module& m);
static uint64_t mapModule(const std::string& name,const std::string& adapterPath,const char* expectedHash=nullptr,
                          bool relocateScratch=false) {
    Module* loaded=nullptr;
    {
        std::lock_guard<std::recursive_mutex> guard(loaderLock);
        if(auto m=byName(name))return m->initialized?m->image->base():0;
        if(adapterPath.empty()&&!loadable(name))return 0;
        std::string path=adapterPath;
        struct stat st;
        if(path.empty()) {
            for(auto const& directory:searchDirectories()) {
                auto candidate=directory+"/"+name+".dll";
                if(stat(candidate.c_str(),&st)==0){path=candidate;break;}
            }
        }
        if(path.empty()){log("Modulo "+name+".dll nao encontrado nas pastas de DLL do host");return 0;}
        auto module=std::make_unique<Module>();
        auto& m=*module;
        m.name=name;m.path=path;
        try {
            struct stat info;
            if(stat(path.c_str(),&info)==0)log("Lendo "+path+" ("+std::to_string(uint64_t(info.st_size))+" bytes)");
            auto bytes=readFile(path);
            if(bytes.empty())throw std::runtime_error("arquivo vazio ou ilegivel");
            auto digest=sha256Hex(bytes.data(),bytes.size());
            log("Carregando "+name+".dll: "+path+" ("+std::to_string(bytes.size())+" bytes, SHA-256 "+digest+")");
            if(!adapterPath.empty()&&(!expectedHash||digest!=expectedHash))
                throw std::runtime_error("Extra Options: versao de DLL desconhecida");
            m.parsed=std::make_unique<PeImage>(std::move(bytes));
            // Optional plugins use host APIs only. Reject incomplete bindings
            // before allocating permanent import stubs or consuming TLS slots.
            // Like WinMM, the pinned platform uses diagnostic import stops for
            // optional Windows features. Require full binding for its plugins.
            if(expectedHash&&name!="winmm"&&name!="d3dcompiler_47") {
                std::string missing;
                for(const auto& item:m.parsed->imports) {
                    if(!item.byOrdinal&&hostExport(hostLibrary(item.library),item.symbol.c_str()))continue;
                    missing+=" "+item.library+"!"+(item.byOrdinal?"#"+std::to_string(item.ordinal):item.symbol);
                }
                if(!missing.empty())throw std::runtime_error("imports indisponiveis:"+missing);
            }
            m.firstSlot=nextSlot;nextSlot+=uint32_t(m.parsed->imports.size());
            auto stubs=static_cast<uint8_t*>(buildImportStubs(m.firstSlot,m.parsed->imports.size()));
            if(m.parsed->directories[9].size)m.tlsIndex=nextTlsIndex++;
            if(m.tlsIndex>=ThreadBlock::TlsSlots)throw std::runtime_error("Indices de TLS esgotados");
            // A DLL the host loads that this one imports from comes first
            // (avcodec-62 imports from avutil-60, title 1.03).
            for(auto const& item:m.parsed->imports) {
                auto dependency=baseName(item.library);
                if(dependency!=name&&loadable(dependency)&&!byName(dependency))loadModule(dependency);
            }
            unsigned bound=0;std::string unbound;
            // Imports from the host's libraries, or from a DLL already loaded
            // (vkd3d-proton's DLLs load each other with LoadLibrary instead).
            m.image=std::make_unique<Image>(*m.parsed,[&](const Import& item,unsigned slot)->void* {
                auto library=hostLibrary(item.library);
                if(!item.byOrdinal) {
                    if(relocateScratch&&library=="kernel32"&&item.symbol=="VirtualAlloc") {
                        ++bound;
                        return guestScratchAllocator();
                    }
                    if(auto address=hostExport(library,item.symbol.c_str())){++bound;return const_cast<void*>(address);}
                    if(auto other=byName(baseName(item.library)))
                        if(auto address=exportOf(*other,item.symbol.c_str(),0)){++bound;return address;}
                }
                if(unbound.size()<4000)unbound+=" "+item.library+"!"+(item.byOrdinal?"#"+std::to_string(item.ordinal):item.symbol);
                return stubs+size_t(slot)*ImportStubSize;
            },m.tlsIndex,true,true);
            parseExports(m);
            if(!m.image->mixedBlocks().empty()) {
                std::string list;
                for(auto rva:m.image->mixedBlocks())list+=" "+hex(rva);
                log(name+".dll: blocos de "+std::to_string(platform::protectionGranularity())+" bytes com secoes de protecoes diferentes recebem a uniao delas:"+list+
                    "; gravaveis e executaveis ao mesmo tempo: "+std::to_string(m.image->writableExecutableBlocks()));
            }
            probePages(m);
            if(m.tlsIndex)m.tlsCallbacks=m.image->tlsCallbacks();
            log(name+".dll mapeado em "+hex(m.image->base())+(m.image->base()==m.parsed->imageBase?" (base preferida)":" (relocado)")+
                ": "+std::to_string(bound)+" de "+std::to_string(m.parsed->imports.size())+" imports no host, "+
                std::to_string(m.names.size())+" exports"+(m.tlsIndex?", TLS indice "+std::to_string(m.tlsIndex):""));
            if(!unbound.empty())log(name+".dll: imports sem implementacao (paradas de diagnostico se chamados):"+unbound);
        }catch(std::exception const& e) {
            log("Modulo "+name+".dll nao carregado: "+e.what());
            return 0;
        }
        modules.push_back(std::move(module));
        // Every running engine thread gets its TLS block, as Windows does
        // for a DLL loaded at run time. A block whose TLS array is no longer
        // mapped is skipped and named (title 1.46: the 1.0.2 engine's
        // d3d12core load faulted writing one).
        if(m.tlsIndex) {
            int null=::open("/dev/null",O_WRONLY);
            for(auto& t:threadBlocks) {
                if(null>=0&&::write(null,t.first->slots()+m.tlsIndex,sizeof(void*))!=ssize_t(sizeof(void*))) {
                    log(name+".dll: TLS da thread "+std::to_string(t.first->id())+" nao recebido, a tabela de TLS dela em "+
                        hex(reinterpret_cast<uint64_t>(t.first->slots()))+" nao esta mapeada (errno "+std::to_string(errno)+")");
                    continue;
                }
                giveTlsBlock(*t.first,m);
            }
            if(null>=0)::close(null);
        }
        loaded=&m;
    }
    if(name=="winmm")return loaded->image->base();
    return initializeModule(*loaded);
}
static uint64_t initializeModule(Module& m) {
    const auto& name=m.name;
    for(auto callback:m.tlsCallbacks)guestCallTlsCallback(callback,m.image->base(),DllProcessAttach);
    if(m.parsed->entryPoint&&!guestCallDllMain(m.image->entryAddress(),m.image->base(),DllProcessAttach,nullptr)) {
        log(name+".dll: DllMain(DLL_PROCESS_ATTACH) retornou FALSE");
        return 0;
    }
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    m.initialized=true;
    log(name+".dll inicializado (callbacks TLS e DllMain)");
    return m.image->base();
}
uint64_t mapExtraOptions(const std::string& engineDirectory) {
    auto path=engineDirectory+"/winmm.dll";
    struct stat info;
    if(stat(path.c_str(),&info)!=0||!S_ISREG(info.st_mode))return 0;
    if(info.st_size!=1020416) {
        log("Extra Options: tamanho de winmm.dll diferente da versao 0.6.1");
        return 0;
    }
    return mapModule("winmm",path,"97c3eec397b355431c61f7e9cdbe603d13db4290bb69c86c55e3806519811508");
}
bool attachExtraOptions(uint64_t base) {
    win32::mountFh2ModFolder();
    Module* module;
    {
        std::lock_guard<std::recursive_mutex> guard(loaderLock);
        module=containing(base);
    }
    return module&&initializeModule(*module)!=0;
}
uint64_t loadModule(const std::string& wanted) {
    auto name=baseName(wanted);
    // The adapter itself requests the system WinMM to forward timer calls.
    if(name=="winmm"&&wanted.find_first_of("\\/")!=std::string::npos)return 0;
    // The bridge loads a specific proxy by absolute path. Keep bare and
    // System32 compiler requests on the host's shader implementation.
    if(name=="d3dcompiler_47") {
        if(wanted!="E:\\PC\\FH2\\d3dcompiler_47.dll"||!findModule("fh2modplatform"))return 0;
        auto path=win32::hostPath(win32::utf16(wanted));
        if(path.empty())return 0;
        return mapModule(name,path,"97ea1c630f7898f1c8489ffe2447db0dfb0a3eaa071f327f47bcc586e87f0bfe");
    }
    // NoPause hooks desktop focus and controller APIs and crashes FH3 on PS5.
    if(name=="nopause") {
        log("Extra Options: NoPause desativado (incompativel com PS5)");
        return 0;
    }
    // Even local playback needs Windows imports unavailable on Playmuth.
    if(name=="groovemusicradio") {
        log("Extra Options: GrooveMusicRadio desativado (reproducao local indisponivel)");
        return 0;
    }
    // Extra Options 0.6.1 requests its plugins by absolute guest path.
    // Restrict loading to verified external binaries in the runtime's mods folder.
    struct Plugin {const char* name;const char16_t* root;size_t size;const char* digest;bool platform=false;};
    static constexpr Plugin plugins[]={
        {"e4e40836dce679e68d1ae803aadd848710b438907b00e194f8f94c5f4f410df4",u"E:\\PC\\FH2\\fh2-mods\\",2456064,
         "9327ca02e66d318c84bdef0e32860fdc54dcfe10c96ff02293b76d55a0756c9c",true},
        {CarPluginHash,u"E:\\PC\\FH2\\fh2-mods\\",412672,
         "57aceb0b1562565a2358e1e777c86b16480c262a7b7290aa06f520562d066893",true},
        {"fh2modplatform",u"E:\\PC\\FH2\\mods\\FH2 Mod Platform\\plugins\\",155136,
         "f3ac3ce1fbc0b44f21b7ec8c629cecb5e04539f0379122b10356cc42fcddfd26"},
        {"eo_garageenginerev",u"E:\\PC\\FH2\\mods\\Forza Horizon 2\\",13824,
         "ba6b6df6446c1c0d9f6045759b57e215ba00fe26b9d40e075907dffd56e98031"},
        {"eo_weathercontrol",u"E:\\PC\\FH2\\mods\\Forza Horizon 2\\",40448,
         "5399ac6225c5a038af6bef96fa9f3224505c68f6acf91fbef4edba19d349b4c9"}
    };
    const bool platformPath=wanted.rfind(R"(E:\PC\FH2\fh2-mods\)",0)==0;
    const auto key=platformPath?pluginNameHash(name):name;
    for(const auto& plugin:plugins) {
        if(platformPath!=plugin.platform||key!=plugin.name)continue;
        if(!findModule("winmm"))return 0;
        if(plugin.platform&&!findModule("d3dcompiler_47"))return 0;
        auto full=win32::utf16(wanted);
        // Extra Options 0.6.1 moves legacy mod folders under the game name.
        const bool migratedBridge=name=="fh2modplatform"&&
            full==u"E:\\PC\\FH2\\mods\\Forza Horizon 2\\FH2 Mod Platform\\plugins\\FH2ModPlatform.dll";
        if(!migratedBridge&&full.find(plugin.root)!=0)return 0;
        if(full.find(u"..")!=full.npos||full.find(u'/')!=full.npos)return 0;
        auto path=win32::hostPath(full);
        struct stat info;
        if(path.empty()||stat(path.c_str(),&info)||!S_ISREG(info.st_mode)) {
            log("Extra Options: plugin nao encontrado: "+wanted);
            return 0;
        }
        if(uint64_t(info.st_size)!=plugin.size) {
            log("Extra Options: tamanho inesperado de "+wanted+": "+std::to_string(info.st_size));
            return 0;
        }
        return mapModule(name,path,plugin.digest,key==CarPluginHash);
    }
    return mapModule(name,{});
}
// Numeric PE resources used by the platform to read a plugin's version.
// Directory offsets are relative to the root, data RVAs to the image.
namespace {
struct ResourceData {uint32_t rva,size,codePage,reserved;};
const ResourceData* findResource(const PeImage& image,uint32_t type,uint32_t name) {
    auto directory=image.directories[2];
    if(!directory.size)return nullptr;
    const auto& bytes=image.bytes();
    for(const auto& section:image.sections) {
        if(directory.rva<section.rva)continue;
        uint64_t delta=directory.rva-section.rva;
        if(delta+directory.size>section.fileSize)continue;
        const auto root=bytes.data()+section.fileOffset+delta;
        uint32_t offset=0;
        for(unsigned level=0;level<3;++level) {
            if(offset>directory.size||directory.size-offset<16)return nullptr;
            uint16_t counts[2];
            std::memcpy(counts,root+offset+12,sizeof counts);
            offset+=16;
            unsigned entries=unsigned(counts[0])+counts[1];
            if(entries>(directory.size-offset)/8)return nullptr;
            bool found=false;
            for(unsigned i=counts[0];i<entries;++i) {
                uint32_t entry[2];
                std::memcpy(entry,root+offset+i*8,sizeof entry);
                if(level<2&&entry[0]!=(level==0?type:name))continue;
                if(bool(entry[1]&0x80000000u)!=(level<2))return nullptr;
                offset=entry[1]&0x7fffffffu;
                found=true;
                break;
            }
            if(!found)return nullptr;
        }
        if(offset>directory.size||directory.size-offset<sizeof(ResourceData))return nullptr;
        return reinterpret_cast<const ResourceData*>(root+offset);
    }
    return nullptr;
}
// Keep the PE file buffer private. A resource handle refers to a validated
// directory entry in a module that stays loaded for the process lifetime.
std::unordered_map<void*,std::pair<uint64_t,ResourceData>> resources;
}
extern "C" void* win_FindResourceW(void* module,const uint16_t* name,const uint16_t* type) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto base=reinterpret_cast<uint64_t>(module);
    auto m=containing(base);
    if(!m||m->image->base()!=base){win32::setLastError(1812);return nullptr;}
    auto id=reinterpret_cast<uintptr_t>(name),kind=reinterpret_cast<uintptr_t>(type);
    if(id>65535||kind>65535){win32::setLastError(1814);return nullptr;}
    auto entry=findResource(*m->parsed,uint32_t(kind),uint32_t(id));
    if(!entry){win32::setLastError(1814);return nullptr;}
    ResourceData data;
    std::memcpy(&data,entry,sizeof data);
    if(uint64_t(data.rva)+data.size>m->parsed->imageSize){win32::setLastError(1812);return nullptr;}
    auto handle=reinterpret_cast<void*>(base+data.rva);
    resources[handle]={base,data};
    return handle;
}
extern "C" uint32_t win_SizeofResource(void* module,void* resource) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto entry=resources.find(resource);
    if(entry==resources.end()||entry->second.first!=reinterpret_cast<uint64_t>(module)) {
        win32::setLastError(6);
        return 0;
    }
    return entry->second.second.size;
}
extern "C" void* win_LoadResource(void* module,void* resource) {
    return win_SizeofResource(module,resource)?resource:nullptr;
}
extern "C" void* win_LockResource(void* data){return data;}
uint64_t queryModuleRange(uint64_t address,uint64_t& end) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    for(const auto& module:modules) {
        if(!module->image)continue;
        auto& image=*module->image;
        if(image.contains(address)) {
            end=image.base()+image.size();
            return image.base();
        }
        if(image.base()>address&&image.base()<end)end=image.base();
    }
    return 0;
}
uint64_t moduleContaining(uint64_t address) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto m=containing(address);
    return m?m->image->base():0;
}
uint64_t findModule(const std::string& name) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto m=byName(baseName(name));
    return m&&m->initialized?m->image->base():0;
}
std::vector<uint64_t> moduleBases() {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    std::vector<uint64_t> bases;
    for(auto& m:modules)if(m->initialized)bases.push_back(m->image->base());
    return bases;
}
std::string moduleWindowsPath(uint64_t base) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto m=containing(base);
    if(!m)return std::string();
    // A DLL from a folder the engine sees (data\bin on E:) is named by its real
    // path: the engine hashes its dependencies by that name (title 0.59).
    for(auto const& mount:win32::process().mounts) {
        auto const& host=mount.host;
        if(m->path.size()>host.size()&&m->path.compare(0,host.size(),host)==0&&m->path[host.size()]=='/') {
            auto rest=m->path.substr(host.size());
            for(auto& c:rest)if(c=='/')c='\\';
            return win32::utf8(reinterpret_cast<const uint16_t*>(mount.guest.data()),mount.guest.size())+rest;
        }
    }
    return "C:\\windows\\system32\\"+m->name+".dll";
}
void* moduleExport(uint64_t base,const char* name) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    auto m=containing(base);
    return m?exportOf(*m,name,0):nullptr;
}
std::string describeModuleAddress(uint64_t address) {
    std::unique_lock<std::recursive_mutex> guard(loaderLock,std::try_to_lock);
    if(!guard.owns_lock())return {};
    auto m=containing(address);
    return m?m->name+"+"+hex(address-m->image->base()):std::string();
}
std::string moduleImportName(uint32_t slot) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    for(auto& m:modules) {
        if(slot<m->firstSlot||slot-m->firstSlot>=m->parsed->imports.size())continue;
        auto const& item=m->parsed->imports[slot-m->firstSlot];
        return m->name+".dll -> "+item.library+"!"+(item.byOrdinal?"#"+std::to_string(item.ordinal):item.symbol);
    }
    return "#"+std::to_string(slot);
}
// The notifications run without the loader lock, like loadModule's.
void attachThreadToModules(ThreadBlock& block,bool notify) {
    std::vector<Module*> initialized;
    {
        std::lock_guard<std::recursive_mutex> guard(loaderLock);
        threadBlocks[&block];
        for(auto& m:modules)if(m->tlsIndex)giveTlsBlock(block,*m);
        for(auto& m:modules)if(m->initialized)initialized.push_back(m.get());
    }
    if(notify)for(auto m:initialized)notifyModule(*m,DllThreadAttach);
}
void detachThreadFromModules(ThreadBlock& block,bool notify) {
    std::vector<Module*> initialized;
    {
        std::lock_guard<std::recursive_mutex> guard(loaderLock);
        for(auto& m:modules)if(m->initialized)initialized.push_back(m.get());
    }
    if(notify)for(auto m=initialized.rbegin();m!=initialized.rend();++m)notifyModule(**m,DllThreadDetach);
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    threadBlocks.erase(&block);
}
void forgetThreadBlock(ThreadBlock& block) {
    std::lock_guard<std::recursive_mutex> guard(loaderLock);
    threadBlocks.erase(&block);
}
}
