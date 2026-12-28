// The host's vulkan-1.dll for Windows modules (vkd3d-proton loads it with
// LoadLibrary and asks GetProcAddress only for vkGetInstanceProcAddr). Every
// command resolves to its Windows x64 adapter in vulkan_abi.c, after the
// driver's own function is stored in the adapter's slot.
#include "../win32/FolderBrowser.h"
#include "Radv.h"
#include "VulkanAbi.h"
#include "../guest_abi.h"
#include "../win32/Win32.h"
#include <cstring>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "../HostHeap.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

using azimuth::win32::log;

namespace {
using GetProc=void*(*)(void*,const char*);
using EnumerateInstance=int32_t(*)(const char*,uint32_t*,void*);
using EnumerateDevice=int32_t(*)(void*,const char*,uint32_t*,void*);
struct ExtensionProperties {char name[256];uint32_t specVersion;};   // VkExtensionProperties
static_assert(sizeof(ExtensionProperties)==260,"VkExtensionProperties");
constexpr int32_t Success=0,Incomplete=5,ErrorInitializationFailed=-3;

// Extensions whose create infos or commands hand the driver callbacks it
// would call with the System V convention: not offered, and their commands
// resolve to null.
const char* const HiddenExtensions[]={"VK_EXT_debug_utils","VK_EXT_debug_report","VK_EXT_device_memory_report"};
const char* const HiddenCommands[]={"vkCreateDebugUtilsMessengerEXT","vkCreateDebugReportCallbackEXT"};

// Instance extensions the host offers when the driver lacks them:
// VK_KHR_win32_surface, which vkd3d-proton requires, and VK_KHR_surface under
// it. Their commands are the host's own; the driver never sees them.
struct Provided {const char* extension;uint32_t version;};
const Provided ProvidedExtensions[]={{"VK_KHR_surface",25},{"VK_KHR_win32_surface",6}};
// The driver's own instance extensions, from the last enumeration.
std::set<std::string> driverInstanceNames;
// Surface extensions the host enables on the application's instance when the
// driver has them: the game's swap chain is presented on one of their
// surfaces (the driver's WSI shows it through VideoOut).
const char* const PresentExtensions[]={"VK_KHR_display","VK_EXT_headless_surface"};
const char* const HostCommands[]={"vkCreateWin32SurfaceKHR","vkGetPhysicalDeviceWin32PresentationSupportKHR"};

std::mutex lock;
extern std::mutex overlayLock;   // the overlay's (end of this file)
extern VkInstance overlayInstance;
GetProc driverDeviceProcAddr;
EnumerateInstance driverInstanceExtensions;
EnumerateDevice driverDeviceExtensions;
using CreateInstance=int32_t(*)(const VkInstanceCreateInfo*,const void*,VkInstance*);
CreateInstance driverCreateInstance;
std::set<std::string> reported;

GetProc driver(){return reinterpret_cast<GetProc>(azimuth::gpu::driverInstanceProcAddr());}
const std::unordered_map<std::string,const GuestVulkanCommand*>& commands() {
    static auto table=[] {
        std::unordered_map<std::string,const GuestVulkanCommand*> map;
        for(auto c=guestVulkanCommands;c->name;++c)map.emplace(c->name,c);
        return map;
    }();
    return table;
}
const void* exported(const char* name) {
    for(auto e=guestExports;e->name;++e)
        if(!std::strcmp(e->library,"vulkan_1")&&!std::strcmp(e->name,name))return e->address;
    return nullptr;
}
void reportOnce(const std::string& text){if(reported.insert(text).second)log(text);}
bool hidden(const char* name) {
    for(auto h:HiddenCommands)if(!std::strcmp(h,name))return true;
    return false;
}

// `device`: resolved through vkGetDeviceProcAddr on `object`, else through
// vkGetInstanceProcAddr (object = instance or null).
void* resolve(void* object,const char* name,bool device) {
    if(!name)return nullptr;
    GetProc instanceProc=driver();
    if(!instanceProc)return nullptr;
    std::lock_guard<std::mutex> guard(lock);
    // The driver's vkGetDeviceProcAddr is one function for every device; it
    // needs an instance to be looked up.
    if(!driverDeviceProcAddr&&object&&!device)
        driverDeviceProcAddr=reinterpret_cast<GetProc>(instanceProc(object,"vkGetDeviceProcAddr"));
    if(!std::strcmp(name,"vkGetInstanceProcAddr")||!std::strcmp(name,"vkGetDeviceProcAddr"))
        return const_cast<void*>(exported(name));
    if(hidden(name))return nullptr;
    for(auto h:HostCommands)if(!std::strcmp(h,name))return const_cast<void*>(commands().at(name)->adapter);
    auto found=commands().find(name);
    if(found==commands().end()) {
        if(instanceProc(device?nullptr:object,name))reportOnce(std::string("Vulkan: o driver tem ")+name+", mas o host nao tem adaptador");
        return nullptr;
    }
    auto command=found->second;
    void* function=nullptr;
    if(device)function=driverDeviceProcAddr?driverDeviceProcAddr(object,name):nullptr;
    else function=instanceProc(object,name);
    if(!function)return nullptr;
    if(!command->driver) {
        // Hand-written adapters (extension lists) call the host, which calls these.
        if(!std::strcmp(name,"vkCreateInstance"))driverCreateInstance=reinterpret_cast<CreateInstance>(function);
        else if(!std::strcmp(name,"vkEnumerateInstanceExtensionProperties"))driverInstanceExtensions=reinterpret_cast<EnumerateInstance>(function);
        else if(!std::strcmp(name,"vkEnumerateDeviceExtensionProperties"))driverDeviceExtensions=reinterpret_cast<EnumerateDevice>(function);
    } else *command->driver=function;
    return const_cast<void*>(command->adapter);
}

bool hiddenExtension(const char* name) {
    for(auto h:HiddenExtensions)if(!std::strncmp(h,name,256))return true;
    return false;
}
// The driver's list without the hidden extensions and, for the instance,
// with the ones the host provides, in the Vulkan two-call form.
template<class Call>int32_t extensions(Call call,uint32_t* count,void* out,bool instance) {
    if(!count)return ErrorInitializationFailed;
    std::vector<ExtensionProperties> all;int32_t result;
    do {
        uint32_t total=0;
        if((result=call(&total,nullptr))!=Success)return result;
        all.resize(total);
        result=call(&total,all.data());
        all.resize(total);
    } while(result==Incomplete);
    if(result!=Success)return result;
    std::vector<ExtensionProperties> shown;
    for(auto& e:all)if(!hiddenExtension(e.name))shown.push_back(e);
    if(instance) {
        std::lock_guard<std::mutex> guard(lock);
        for(auto& e:all)driverInstanceNames.insert(e.name);
        for(auto& p:ProvidedExtensions) {
            if(driverInstanceNames.count(p.extension))continue;
            ExtensionProperties added{};std::strncpy(added.name,p.extension,sizeof added.name-1);added.specVersion=p.version;
            shown.push_back(added);
        }
    }
    if(!out){*count=uint32_t(shown.size());return Success;}
    uint32_t copied=*count<shown.size()?*count:uint32_t(shown.size());
    std::memcpy(out,shown.data(),copied*sizeof(ExtensionProperties));
    *count=copied;
    return copied<shown.size()?Incomplete:Success;
}
}

extern "C" void* win_vkGetInstanceProcAddr(void* instance,const char* name){return resolve(instance,name,false);}
extern "C" void* win_vkGetDeviceProcAddr(void* device,const char* name){return resolve(device,name,true);}

extern "C" const void* hostVulkanAllocator(const void* allocator) {
    if(allocator) {
        std::lock_guard<std::mutex> guard(lock);
        reportOnce("Vulkan: VkAllocationCallbacks do chamador ignorado (callbacks na convencao do Windows); o driver usa a propria alocacao");
    }
    return nullptr;
}
extern "C" int32_t hostVulkanInstanceExtensions(const char* layer,uint32_t* count,void* properties) {
    auto call=driverInstanceExtensions;
    if(!call)return ErrorInitializationFailed;
    return extensions([&](uint32_t* n,void* p){return call(layer,n,p);},count,properties,!layer);
}
extern "C" int32_t hostVulkanDeviceExtensions(void* physicalDevice,const char* layer,uint32_t* count,void* properties) {
    auto call=driverDeviceExtensions;
    if(!call)return ErrorInitializationFailed;
    return extensions([&](uint32_t* n,void* p){return call(physicalDevice,layer,n,p);},count,properties,false);
}

// The application's create info with the host's own extensions taken out.
extern "C" int32_t hostVulkanCreateInstance(const void* info,void* instance) {
    auto call=driverCreateInstance;
    if(!call||!info||!instance)return ErrorInitializationFailed;
    VkInstanceCreateInfo copy=*static_cast<const VkInstanceCreateInfo*>(info);
    std::vector<const char*> names;std::string list,provided;
    for(uint32_t n=0;n<copy.enabledExtensionCount;++n) {
        auto name=copy.ppEnabledExtensionNames[n];
        bool host=false;
        {
            std::lock_guard<std::mutex> guard(lock);
            for(auto& p:ProvidedExtensions)host=host||(!std::strcmp(p.extension,name)&&!driverInstanceNames.count(name));
        }
        (host?provided:list)+=std::string(" ")+name;
        if(!host)names.push_back(name);
    }
    {
        std::lock_guard<std::mutex> guard(lock);
        for(auto extra:PresentExtensions) {
            bool asked=false;
            for(auto n:names)asked=asked||!std::strcmp(n,extra);
            if(!asked&&driverInstanceNames.count(extra)){names.push_back(extra);list+=std::string(" ")+extra+" (para apresentar)";}
        }
    }
    copy.enabledExtensionCount=uint32_t(names.size());
    copy.ppEnabledExtensionNames=names.empty()?nullptr:names.data();
    int32_t result=call(&copy,nullptr,static_cast<VkInstance*>(instance));
    if(result>=0){std::lock_guard<std::mutex> guard(overlayLock);overlayInstance=*static_cast<VkInstance*>(instance);}
    log("Vulkan: vkCreateInstance "+std::to_string(result)+"; extensoes do driver:"+(list.empty()?" nenhuma":list)+
        (provided.empty()?"":"; do host:"+provided));
    return result;
}
// The surface the game's swap chain presents on (title 0.93): a display plane
// surface on the driver's display when it is the VideoOut one, else a headless
// surface. The choice and what the driver offered are logged.
extern "C" int32_t hostVulkanPresentSurface(void* instance,void* physicalDevice,uint64_t* surface) {
    if(!surface)return ErrorInitializationFailed;
    *surface=0;
    auto get=driver();
    if(!get||!instance)return ErrorInitializationFailed;
    auto proc=[&](const char* name){return get(instance,name);};
    auto vkInstance=static_cast<VkInstance>(instance);
    auto physical=static_cast<VkPhysicalDevice>(physicalDevice);
    auto displays=reinterpret_cast<PFN_vkGetPhysicalDeviceDisplayPropertiesKHR>(proc("vkGetPhysicalDeviceDisplayPropertiesKHR"));
    auto modes=reinterpret_cast<PFN_vkGetDisplayModePropertiesKHR>(proc("vkGetDisplayModePropertiesKHR"));
    auto planes=reinterpret_cast<PFN_vkGetPhysicalDeviceDisplayPlanePropertiesKHR>(proc("vkGetPhysicalDeviceDisplayPlanePropertiesKHR"));
    auto createDisplay=reinterpret_cast<PFN_vkCreateDisplayPlaneSurfaceKHR>(proc("vkCreateDisplayPlaneSurfaceKHR"));
    auto createHeadless=reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(proc("vkCreateHeadlessSurfaceEXT"));
    std::string report="Vulkan: superficie para o swap chain;";
    if(displays&&modes&&planes&&createDisplay&&physical) {
        uint32_t count=0;displays(physical,&count,nullptr);
        std::vector<VkDisplayPropertiesKHR> list(count);
        if(count)displays(physical,&count,list.data());
        report+=" "+std::to_string(count)+" tela(s):";
        for(auto& d:list)report+=std::string(" \"")+(d.displayName?d.displayName:"?")+"\" "+std::to_string(d.physicalResolution.width)+"x"+std::to_string(d.physicalResolution.height);
        for(auto& d:list) {
            if(!d.displayName||!std::strstr(d.displayName,"VideoOut"))continue;
            uint32_t modeCount=0;modes(physical,d.display,&modeCount,nullptr);
            std::vector<VkDisplayModePropertiesKHR> modeList(modeCount);
            if(modeCount)modes(physical,d.display,&modeCount,modeList.data());
            if(modeList.empty()){report+="; tela sem modos";break;}
            // The mode at the display's own resolution, else the first.
            auto mode=modeList[0];
            for(auto& m:modeList)if(m.parameters.visibleRegion.width==d.physicalResolution.width&&m.parameters.visibleRegion.height==d.physicalResolution.height){mode=m;break;}
            uint32_t planeCount=0;planes(physical,&planeCount,nullptr);
            std::vector<VkDisplayPlanePropertiesKHR> planeList(planeCount);
            if(planeCount)planes(physical,&planeCount,planeList.data());
            VkDisplaySurfaceCreateInfoKHR info{};
            info.sType=VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR;
            info.displayMode=mode.displayMode;info.planeIndex=0;
            info.planeStackIndex=planeList.empty()?0:planeList[0].currentStackIndex;
            info.transform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;info.globalAlpha=1.0f;info.alphaMode=VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
            info.imageExtent=mode.parameters.visibleRegion;
            VkSurfaceKHR created=VK_NULL_HANDLE;
            int32_t result=createDisplay(vkInstance,&info,nullptr,&created);
            log(report+"; vkCreateDisplayPlaneSurfaceKHR "+std::to_string(result)+" no modo "+std::to_string(info.imageExtent.width)+"x"+
                std::to_string(info.imageExtent.height)+" a "+std::to_string(mode.parameters.refreshRate)+" mHz");
            if(result==Success){*surface=uint64_t(created);return Success;}
            break;
        }
    }else report+=" sem VK_KHR_display;";
    if(!createHeadless){log(report+" sem VK_EXT_headless_surface; nenhuma superficie");return ErrorInitializationFailed;}
    VkHeadlessSurfaceCreateInfoEXT info{};info.sType=VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT;
    VkSurfaceKHR created=VK_NULL_HANDLE;
    int32_t result=createHeadless(vkInstance,&info,nullptr,&created);
    log(report+" vkCreateHeadlessSurfaceEXT "+std::to_string(result));
    if(result==Success)*surface=uint64_t(created);
    return result;
}
// The game's swap chain asks the host's surface factory (SwapChain.cpp), not
// vkCreateWin32SurfaceKHR, for its surface.
extern "C" int32_t hostVulkanCreateWin32Surface(void*,const void*,uint64_t* surface) {
    if(surface)*surface=0;
    std::lock_guard<std::mutex> guard(lock);
    reportOnce("Vulkan: vkCreateWin32SurfaceKHR nao suportado; o swap chain do jogo usa a superficie do host");
    return ErrorInitializationFailed;
}
extern "C" uint32_t hostVulkanWin32PresentationSupport(void*,uint32_t){return 1;}
extern "C" void hostVulkanError(const char* command,int32_t result) {
    std::lock_guard<std::mutex> guard(lock);
    reportOnce(std::string("Vulkan: ")+command+" devolveu "+std::to_string(result)+" (erro do driver)");
}

// ---- Device memory for the memory report (title 1.57) ----------------------
namespace {
std::mutex memoryLock;
struct LiveMemory {uint64_t size;uint32_t type;};
std::unordered_map<uint64_t,LiveMemory> liveMemory;
azimuth::gpu::VulkanMemoryStats memoryTotals;
}
extern "C" void hostVulkanMemoryAllocated(uint64_t memory,uint64_t size,uint32_t type) {
    std::lock_guard<std::mutex> guard(memoryLock);
    liveMemory[memory]={size,type};
    memoryTotals.liveBytes+=size;++memoryTotals.liveCount;memoryTotals.allocatedSince+=size;
    if(type<32)memoryTotals.typeBytes[type]+=size;
    if(memoryTotals.liveBytes>memoryTotals.peakBytes)memoryTotals.peakBytes=memoryTotals.liveBytes;
}
extern "C" void hostVulkanMemoryFreed(uint64_t memory) {
    std::lock_guard<std::mutex> guard(memoryLock);
    auto found=liveMemory.find(memory);
    if(found==liveMemory.end())return;
    memoryTotals.liveBytes-=found->second.size;--memoryTotals.liveCount;memoryTotals.freedSince+=found->second.size;
    if(found->second.type<32)memoryTotals.typeBytes[found->second.type]-=found->second.size;
    liveMemory.erase(found);
}
static uint64_t recoveryTimeUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
extern "C" void hostVulkanReleaseCache(uint64_t requested,VulkanRecovery* recovery) {
    recovery->startUs=recoveryTimeUs();
    recovery->largestBefore=azimuth::directMemoryFree();
    recovery->released=azimuth::releaseCachedPages(requested);
}
extern "C" void hostVulkanReportRecovery(const VulkanRecovery* recovery,uint64_t requested,uint32_t type,int32_t result) {
    const uint64_t elapsed=recoveryTimeUs()-recovery->startUs;
    uint64_t count;
    {
        std::lock_guard<std::mutex> guard(memoryLock);
        count=++memoryTotals.outOfMemory;
        if(recovery->released)++memoryTotals.retries;
        if(result==VK_SUCCESS)++memoryTotals.recovered;
        memoryTotals.releasedBytes+=recovery->released;
        memoryTotals.maxRecoveryUs=std::max(memoryTotals.maxRecoveryUs,elapsed);
    }
    if(count>32)return;
    char text[320];
    std::snprintf(text,sizeof text,"Vulkan: OOM, pedido %llu KiB, tipo %u, maior trecho livre antes %llu KiB, "
                  "reserva devolvida %llu KiB, %s, resultado %d, tempo %llu us",
                  static_cast<unsigned long long>(requested>>10),type,static_cast<unsigned long long>(recovery->largestBefore>>10),
                  static_cast<unsigned long long>(recovery->released>>10),recovery->released?"nova tentativa":"sem nova tentativa",
                  result,static_cast<unsigned long long>(elapsed));
    log(text);
}
extern "C" void hostVulkanMemoryFailed(uint64_t size,uint32_t type,int32_t result) {
    uint64_t live;
    {std::lock_guard<std::mutex> guard(memoryLock);++memoryTotals.failures;memoryTotals.lastFailedSize=size;live=memoryTotals.liveBytes;}
    static std::atomic<unsigned> reports{0};
    if(reports++<20)log("Vulkan: vkAllocateMemory de "+std::to_string(size>>10)+" KiB no tipo "+std::to_string(type)+" falhou ("+
                        std::to_string(result)+"); memoria do dispositivo viva "+std::to_string(live>>20)+" MiB");
}
azimuth::gpu::VulkanMemoryStats azimuth::gpu::vulkanMemoryStats() {
    std::lock_guard<std::mutex> guard(memoryLock);
    auto stats=memoryTotals;
    for(auto& entry:liveMemory)if(entry.second.size>stats.largestLive)stats.largestLive=entry.second.size;
    memoryTotals.allocatedSince=memoryTotals.freedSince=0;
    return stats;
}

// ---- On-screen overlay: frame rate and memory (title 1.61) -----------------
// A panel in the bottom right corner of the game's picture: frames per second
// and the console's direct memory in use. Before each present a command
// buffer copies the panel into the swap chain image (made with transfer
// writes, vulkan_abi.c); it waits on the present's semaphores and the present
// then waits on its own. Any failure turns the overlay off for the run.
namespace {
std::mutex overlayLock;
VkInstance overlayInstance=VK_NULL_HANDLE;
std::atomic<bool> overlayOff{false};
std::atomic<uint64_t> overlayUsed{0},overlayTotal{0},overlayLargestFree{0};
std::atomic<bool> overlayPartial{false};

struct OverlayDevice {
    VkDevice device=VK_NULL_HANDLE;VkPhysicalDevice physical=VK_NULL_HANDLE;
    PFN_vkCreateCommandPool createCommandPool=nullptr;PFN_vkAllocateCommandBuffers allocateCommandBuffers=nullptr;
    PFN_vkFreeCommandBuffers freeCommandBuffers=nullptr;PFN_vkBeginCommandBuffer begin=nullptr;PFN_vkEndCommandBuffer end=nullptr;
    PFN_vkResetCommandBuffer reset=nullptr;PFN_vkCmdPipelineBarrier barrier=nullptr;PFN_vkCmdCopyBufferToImage copy=nullptr;
    PFN_vkQueueSubmit submit=nullptr;PFN_vkCreateFence createFence=nullptr;PFN_vkDestroyFence destroyFence=nullptr;
    PFN_vkWaitForFences waitForFences=nullptr;PFN_vkResetFences resetFences=nullptr;PFN_vkCreateSemaphore createSemaphore=nullptr;
    PFN_vkDestroySemaphore destroySemaphore=nullptr;PFN_vkCreateBuffer createBuffer=nullptr;PFN_vkDestroyBuffer destroyBuffer=nullptr;
    PFN_vkGetBufferMemoryRequirements requirements=nullptr;PFN_vkAllocateMemory allocate=nullptr;PFN_vkFreeMemory free=nullptr;
    PFN_vkBindBufferMemory bind=nullptr;PFN_vkMapMemory map=nullptr;PFN_vkGetSwapchainImagesKHR swapchainImages=nullptr;
    PFN_vkAcquireNextImageKHR acquire=nullptr;PFN_vkQueuePresentKHR present=nullptr;   // the browser's own presents
    VkPhysicalDeviceMemoryProperties memory{};
    std::unordered_map<uint32_t,VkCommandPool> pools;   // by queue family
    bool ready=false;
};
struct OverlayImage {VkCommandBuffer commands=VK_NULL_HANDLE;VkCommandPool pool=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;VkSemaphore done=VK_NULL_HANDLE;};
struct OverlaySwapchain {
    VkDevice device=VK_NULL_HANDLE;VkFormat format=VK_FORMAT_UNDEFINED;VkExtent2D extent{};
    std::vector<VkImage> images;std::vector<OverlayImage> perImage;
    VkBuffer buffer=VK_NULL_HANDLE;VkDeviceMemory memory=VK_NULL_HANDLE;uint8_t* mapped=nullptr;
    uint32_t width=0,height=0,x=0,y=0,scale=1;std::string shown;
    // The file browser (win32/FolderBrowser.cpp), the whole picture, made when first shown.
    VkBuffer browserBuffer=VK_NULL_HANDLE;VkDeviceMemory browserMemory=VK_NULL_HANDLE;uint8_t* browserMapped=nullptr;
    uint64_t browserSerial=~0ull;std::vector<uint32_t> browserPixels;bool browserFailed=false;VkFence acquired=VK_NULL_HANDLE;
};
std::unordered_map<VkDevice,OverlayDevice> overlayDevices;
std::unordered_map<VkQueue,std::pair<VkDevice,uint32_t>> overlayQueues;
std::unordered_map<uint64_t,OverlaySwapchain> overlaySwapchains;
// The engine's last present: which swap chain, on which queue, when.
uint64_t lastSwapchain=0;VkQueue lastQueue=VK_NULL_HANDLE;std::chrono::steady_clock::time_point lastPresent;

void overlayFail(const std::string& why){if(!overlayOff.exchange(true))log("Overlay: desligado ("+why+")");}

// A 5x7 font for what the panel shows; each row is 5 bits, the left pixel the highest.
struct Glyph {char c;uint8_t rows[7];};
const Glyph OverlayFont[]={
    {'0',{14,17,19,21,25,17,14}},{'1',{4,12,4,4,4,4,14}},{'2',{14,17,1,2,4,8,31}},{'3',{31,2,4,2,1,17,14}},
    {'4',{2,6,10,18,31,2,2}},{'5',{31,16,30,1,1,17,14}},{'6',{6,8,16,30,17,17,14}},{'7',{31,1,2,4,8,8,8}},
    {'8',{14,17,17,14,17,17,14}},{'9',{14,17,17,15,1,2,12}},{'B',{30,17,17,30,17,17,30}},{'E',{31,16,16,30,16,16,31}},
    {'F',{31,16,16,30,16,16,16}},{'G',{14,17,16,23,17,17,15}},{'M',{17,27,21,21,17,17,17}},{'P',{30,17,17,30,16,16,16}},
    {'S',{15,16,16,14,1,1,30}},{'.',{0,0,0,0,0,12,12}},{'/',{1,2,2,4,8,8,16}},{'-',{0,0,0,31,0,0,0}},{' ',{0,0,0,0,0,0,0}},
};
const uint8_t* glyphRows(char c){for(auto& g:OverlayFont)if(g.c==c)return g.rows;return OverlayFont[sizeof OverlayFont/sizeof OverlayFont[0]-1].rows;}
constexpr unsigned PanelChars=18,PanelLines=2;

// One pixel in the swap chain's format; false for a format the overlay does not write.
bool packPixel(VkFormat format,uint8_t r,uint8_t g,uint8_t b,uint8_t* out) {
    switch(format) {
    case VK_FORMAT_B8G8R8A8_UNORM:case VK_FORMAT_B8G8R8A8_SRGB:out[0]=b;out[1]=g;out[2]=r;out[3]=255;return true;
    case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:out[0]=r;out[1]=g;out[2]=b;out[3]=255;return true;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:{uint32_t v=uint32_t(r)*1023/255|(uint32_t(g)*1023/255)<<10|(uint32_t(b)*1023/255)<<20|3u<<30;std::memcpy(out,&v,4);return true;}
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:{uint32_t v=uint32_t(b)*1023/255|(uint32_t(g)*1023/255)<<10|(uint32_t(r)*1023/255)<<20|3u<<30;std::memcpy(out,&v,4);return true;}
    default:return false;
    }
}
// Draws the panel's two lines into the mapped buffer (width x height, 4 bytes a pixel).
void drawPanel(OverlaySwapchain& s,const std::string lines[PanelLines],const uint8_t colors[PanelLines][3]) {
    uint8_t background[4],shade[4];
    packPixel(s.format,16,16,16,background);packPixel(s.format,48,48,48,shade);
    for(uint32_t y=0;y<s.height;++y)for(uint32_t x=0;x<s.width;++x) {
        bool edge=x<s.scale||y<s.scale||x>=s.width-s.scale||y>=s.height-s.scale;
        std::memcpy(s.mapped+(size_t(y)*s.width+x)*4,edge?shade:background,4);
    }
    for(unsigned line=0;line<PanelLines;++line) {
        uint8_t ink[4];packPixel(s.format,colors[line][0],colors[line][1],colors[line][2],ink);
        uint32_t top=(2+line*9)*s.scale;
        for(size_t n=0;n<lines[line].size()&&n<PanelChars;++n) {
            const uint8_t* rows=glyphRows(lines[line][n]);
            uint32_t left=(2+uint32_t(n)*6)*s.scale;
            for(uint32_t r=0;r<7;++r)for(uint32_t c=0;c<5;++c) {
                if(!(rows[r]&(16>>c)))continue;
                for(uint32_t dy=0;dy<s.scale;++dy)for(uint32_t dx=0;dx<s.scale;++dx) {
                    uint32_t px=left+c*s.scale+dx,py=top+r*s.scale+dy;
                    if(px<s.width&&py<s.height)std::memcpy(s.mapped+(size_t(py)*s.width+px)*4,ink,4);
                }
            }
        }
    }
}
// The memory figures, refreshed once a second on a thread of their own: the
// walk of the direct memory ranges is too slow for the present.
void startOverlayStats() {
    static std::once_flag once;
    std::call_once(once,[]{
        std::thread([]{
            for(;;) {
                bool complete=true;
                overlayUsed=azimuth::directMemoryUsed(&complete);overlayPartial=!complete;
                overlayTotal=azimuth::directMemoryTotal();overlayLargestFree=azimuth::directMemoryFree();
                std::this_thread::sleep_for(std::chrono::seconds(1));
            }
        }).detach();
    });
}
template<class F>void load(VkDevice device,const char* name,F& out){out=reinterpret_cast<F>(driverDeviceProcAddr?driverDeviceProcAddr(device,name):nullptr);}
uint32_t memoryType(const OverlayDevice& d,uint32_t bits,VkMemoryPropertyFlags wanted) {
    for(uint32_t n=0;n<d.memory.memoryTypeCount;++n)
        if((bits&(1u<<n))&&(d.memory.memoryTypes[n].propertyFlags&wanted)==wanted)return n;
    return ~0u;
}
// A mapped buffer of width x height pixels to copy from (overlayLock held).
bool makeBuffer(OverlayDevice& d,uint32_t width,uint32_t height,VkBuffer& buffer,VkDeviceMemory& memory,uint8_t*& mapped) {
    VkBufferCreateInfo info{};info.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size=VkDeviceSize(width)*height*4;info.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT;info.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
    if(d.createBuffer(d.device,&info,nullptr,&buffer)<0)return false;
    VkMemoryRequirements need{};d.requirements(d.device,buffer,&need);
    uint32_t type=memoryType(d,need.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if(type==~0u)return false;
    VkMemoryAllocateInfo allocation{};allocation.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;allocation.allocationSize=need.size;allocation.memoryTypeIndex=type;
    if(d.allocate(d.device,&allocation,nullptr,&memory)<0)return false;
    if(d.bind(d.device,buffer,memory,0)<0)return false;
    void* p=nullptr;
    if(d.map(d.device,memory,0,VK_WHOLE_SIZE,0,&p)<0||!p)return false;
    mapped=static_cast<uint8_t*>(p);
    return true;
}
bool makeBuffer(OverlayDevice& d,OverlaySwapchain& s){return makeBuffer(d,s.width,s.height,s.buffer,s.memory,s.mapped);}
// The command buffer, fence and semaphore of one swap chain image (overlayLock held).
bool makeImage(OverlayDevice& d,uint32_t family,OverlayImage& image) {
    auto& pool=d.pools[family];
    if(!pool) {
        VkCommandPoolCreateInfo info{};info.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;info.queueFamilyIndex=family;
        if(d.createCommandPool(d.device,&info,nullptr,&pool)<0){pool=VK_NULL_HANDLE;return false;}
    }
    VkCommandBufferAllocateInfo allocation{};allocation.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocation.commandPool=pool;allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;allocation.commandBufferCount=1;
    if(d.allocateCommandBuffers(d.device,&allocation,&image.commands)<0)return false;
    image.pool=pool;
    VkFenceCreateInfo fence{};fence.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;fence.flags=VK_FENCE_CREATE_SIGNALED_BIT;
    VkSemaphoreCreateInfo semaphore{};semaphore.sType=VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    return d.createFence(d.device,&fence,nullptr,&image.fence)>=0&&d.createSemaphore(d.device,&semaphore,nullptr,&image.done)>=0;
}
void destroySwapchain(OverlayDevice& d,OverlaySwapchain& s) {
    for(auto& image:s.perImage) {
        if(image.fence){d.waitForFences(d.device,1,&image.fence,VK_TRUE,1000000000ull);d.destroyFence(d.device,image.fence,nullptr);}
        if(image.done)d.destroySemaphore(d.device,image.done,nullptr);
        if(image.commands)d.freeCommandBuffers(d.device,image.pool,1,&image.commands);
    }
    if(s.buffer)d.destroyBuffer(d.device,s.buffer,nullptr);
    if(s.memory)d.free(d.device,s.memory,nullptr);   // unmapped with it
    if(s.browserBuffer)d.destroyBuffer(d.device,s.browserBuffer,nullptr);
    if(s.browserMemory)d.free(d.device,s.browserMemory,nullptr);
    if(s.acquired)d.destroyFence(d.device,s.acquired,nullptr);
}
// The browser's picture in its buffer, drawn again when it changed; false
// when no browser is open or its buffer cannot be made (overlayLock held).
bool prepareBrowser(OverlayDevice& d,OverlaySwapchain& s) {
    if(!azimuth::win32::browserActive()){s.browserSerial=~0ull;return false;}
    if(!s.browserBuffer&&!s.browserFailed) {
        s.browserFailed=!makeBuffer(d,s.extent.width,s.extent.height,s.browserBuffer,s.browserMemory,s.browserMapped);
        if(s.browserFailed)log("Overlay: buffer do navegador de arquivos nao foi criado");
    }
    if(!s.browserMapped)return false;
    if(azimuth::win32::drawActiveBrowser(s.browserPixels,int(s.extent.width),int(s.extent.height),s.browserSerial))
        for(size_t n=0;n<s.browserPixels.size();++n) {
            uint32_t v=s.browserPixels[n];
            packPixel(s.format,uint8_t(v>>16),uint8_t(v>>8),uint8_t(v),s.browserMapped+n*4);
        }
    return true;
}
// Copies source into swap chain image `index` once `waits` are signalled;
// the image's own semaphore is signalled when done (overlayLock held).
bool copyToImage(OverlayDevice& d,OverlaySwapchain& s,uint32_t family,uint32_t index,VkQueue queue,uint32_t waitCount,const VkSemaphore* waits,
                 VkImageLayout from,VkBuffer source,uint32_t x,uint32_t y,uint32_t width,uint32_t height) {
    auto& image=s.perImage[index];
    if(!image.commands&&!makeImage(d,family,image)){overlayFail("comandos do overlay nao foram criados");return false;}
    if(d.waitForFences(d.device,1,&image.fence,VK_TRUE,1000000000ull)<0){overlayFail("espera do quadro anterior falhou");return false;}
    d.resetFences(d.device,1,&image.fence);
    d.reset(image.commands,0);
    VkCommandBufferBeginInfo begin{};begin.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.begin(image.commands,&begin);
    VkImageMemoryBarrier toCopy{};toCopy.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toCopy.srcAccessMask=0;toCopy.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    toCopy.oldLayout=from;toCopy.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toCopy.srcQueueFamilyIndex=toCopy.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;toCopy.image=s.images[index];
    toCopy.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    d.barrier(image.commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&toCopy);
    VkBufferImageCopy region{};
    region.bufferRowLength=width;region.bufferImageHeight=height;
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    region.imageOffset={int32_t(x),int32_t(y),0};region.imageExtent={width,height,1};
    d.copy(image.commands,source,s.images[index],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
    VkImageMemoryBarrier toPresent=toCopy;
    toPresent.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;toPresent.dstAccessMask=0;
    toPresent.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;toPresent.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    d.barrier(image.commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0,0,nullptr,0,nullptr,1,&toPresent);
    if(d.end(image.commands)<0){overlayFail("gravar os comandos falhou");return false;}
    std::vector<VkPipelineStageFlags> stages(waitCount,VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkSubmitInfo submit{};submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount=waitCount;submit.pWaitSemaphores=waits;submit.pWaitDstStageMask=stages.data();
    submit.commandBufferCount=1;submit.pCommandBuffers=&image.commands;
    submit.signalSemaphoreCount=1;submit.pSignalSemaphores=&image.done;
    if(int32_t result=d.submit(queue,1,&submit,image.fence);result<0){overlayFail("vkQueueSubmit "+std::to_string(result));return false;}
    return true;
}
}

namespace azimuth::win32 {
bool overlayCanShowBrowser() {
    std::lock_guard<std::mutex> guard(overlayLock);
    return !overlayOff&&!overlaySwapchains.empty();
}
}
extern "C" void hostOverlayDevice(void* physicalDevice,void* device) {
    if(overlayOff)return;
    std::lock_guard<std::mutex> guard(overlayLock);
    auto vk=static_cast<VkDevice>(device);
    OverlayDevice d;d.device=vk;d.physical=static_cast<VkPhysicalDevice>(physicalDevice);
    load(vk,"vkCreateCommandPool",d.createCommandPool);load(vk,"vkAllocateCommandBuffers",d.allocateCommandBuffers);
    load(vk,"vkFreeCommandBuffers",d.freeCommandBuffers);load(vk,"vkBeginCommandBuffer",d.begin);load(vk,"vkEndCommandBuffer",d.end);
    load(vk,"vkResetCommandBuffer",d.reset);load(vk,"vkCmdPipelineBarrier",d.barrier);load(vk,"vkCmdCopyBufferToImage",d.copy);
    load(vk,"vkQueueSubmit",d.submit);load(vk,"vkCreateFence",d.createFence);load(vk,"vkDestroyFence",d.destroyFence);
    load(vk,"vkWaitForFences",d.waitForFences);load(vk,"vkResetFences",d.resetFences);load(vk,"vkCreateSemaphore",d.createSemaphore);
    load(vk,"vkDestroySemaphore",d.destroySemaphore);load(vk,"vkCreateBuffer",d.createBuffer);load(vk,"vkDestroyBuffer",d.destroyBuffer);
    load(vk,"vkGetBufferMemoryRequirements",d.requirements);load(vk,"vkAllocateMemory",d.allocate);load(vk,"vkFreeMemory",d.free);
    load(vk,"vkBindBufferMemory",d.bind);load(vk,"vkMapMemory",d.map);load(vk,"vkGetSwapchainImagesKHR",d.swapchainImages);
    load(vk,"vkAcquireNextImageKHR",d.acquire);load(vk,"vkQueuePresentKHR",d.present);
    auto properties=reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(overlayInstance&&driver()?driver()(overlayInstance,"vkGetPhysicalDeviceMemoryProperties"):nullptr);
    if(properties)properties(d.physical,&d.memory);
    std::string missing;
    auto need=[&](const void* f,const char* name){if(!f)missing+=std::string(" ")+name;};
    need((void*)d.createCommandPool,"vkCreateCommandPool");need((void*)d.allocateCommandBuffers,"vkAllocateCommandBuffers");
    need((void*)d.freeCommandBuffers,"vkFreeCommandBuffers");need((void*)d.begin,"vkBeginCommandBuffer");need((void*)d.end,"vkEndCommandBuffer");
    need((void*)d.reset,"vkResetCommandBuffer");need((void*)d.barrier,"vkCmdPipelineBarrier");need((void*)d.copy,"vkCmdCopyBufferToImage");
    need((void*)d.submit,"vkQueueSubmit");need((void*)d.createFence,"vkCreateFence");need((void*)d.destroyFence,"vkDestroyFence");
    need((void*)d.waitForFences,"vkWaitForFences");need((void*)d.resetFences,"vkResetFences");need((void*)d.createSemaphore,"vkCreateSemaphore");
    need((void*)d.destroySemaphore,"vkDestroySemaphore");need((void*)d.createBuffer,"vkCreateBuffer");need((void*)d.destroyBuffer,"vkDestroyBuffer");
    need((void*)d.requirements,"vkGetBufferMemoryRequirements");need((void*)d.allocate,"vkAllocateMemory");need((void*)d.free,"vkFreeMemory");
    need((void*)d.bind,"vkBindBufferMemory");need((void*)d.map,"vkMapMemory");need((void*)d.swapchainImages,"vkGetSwapchainImagesKHR");
    need((void*)properties,"vkGetPhysicalDeviceMemoryProperties");
    if(!d.memory.memoryTypeCount)missing+=" (tipos de memoria)";
    d.ready=missing.empty();
    if(!d.ready)log("Overlay: desligado neste dispositivo; faltam do driver:"+missing);
    overlayDevices[vk]=d;
}
extern "C" void hostOverlayQueue(void* device,uint32_t family,void* queue) {
    std::lock_guard<std::mutex> guard(overlayLock);
    overlayQueues[static_cast<VkQueue>(queue)]={static_cast<VkDevice>(device),family};
}
extern "C" void hostOverlaySwapchain(void* device,uint64_t swapchain,const void* info,int32_t transfer) {
    if(overlayOff||!info)return;
    std::lock_guard<std::mutex> guard(overlayLock);
    auto found=overlayDevices.find(static_cast<VkDevice>(device));
    if(found==overlayDevices.end()||!found->second.ready)return;
    auto& d=found->second;
    auto create=static_cast<const VkSwapchainCreateInfoKHR*>(info);
    if(!transfer){log("Overlay: o swap chain nao aceita escrita por copia; overlay desligado nele");return;}
    uint8_t probe[4];
    if(!packPixel(create->imageFormat,0,0,0,probe)){log("Overlay: formato "+std::to_string(int(create->imageFormat))+" do swap chain sem suporte; overlay desligado nele");return;}
    OverlaySwapchain s;s.device=d.device;s.format=create->imageFormat;s.extent=create->imageExtent;
    uint32_t count=0;
    auto handle=reinterpret_cast<VkSwapchainKHR>(swapchain);
    if(d.swapchainImages(d.device,handle,&count,nullptr)<0||!count)return;
    s.images.resize(count);
    if(d.swapchainImages(d.device,handle,&count,s.images.data())<0)return;
    s.perImage.resize(count);
    s.scale=std::max(2u,s.extent.height/720);   // 3 at 2160 lines, 2 at 1080 (1.61 had twice this: too large)
    s.width=(PanelChars*6+3)*s.scale;s.height=(PanelLines*9+3)*s.scale;
    if(s.width+8>s.extent.width||s.height+8>s.extent.height)return;
    uint32_t margin=s.extent.height/80;
    s.x=s.extent.width-s.width-margin;s.y=s.extent.height-s.height-margin;
    if(!makeBuffer(d,s)){destroySwapchain(d,s);overlayFail("buffer do painel nao foi criado");return;}
    startOverlayStats();
    log("Overlay: painel de "+std::to_string(s.width)+"x"+std::to_string(s.height)+" em "+std::to_string(s.x)+","+std::to_string(s.y)+
        " de um swap chain "+std::to_string(s.extent.width)+"x"+std::to_string(s.extent.height)+" ("+std::to_string(count)+" imagens, formato "+
        std::to_string(int(s.format))+")");
    overlaySwapchains[swapchain]=std::move(s);
}
extern "C" void hostOverlaySwapchainDestroyed(void*,uint64_t swapchain) {
    std::lock_guard<std::mutex> guard(overlayLock);
    auto found=overlaySwapchains.find(swapchain);
    if(found==overlaySwapchains.end())return;
    auto d=overlayDevices.find(found->second.device);
    if(d!=overlayDevices.end())destroySwapchain(d->second,found->second);
    overlaySwapchains.erase(found);
}
extern "C" int32_t hostOverlayPresent(void* queue,const void* infoPointer,uint64_t* replacement) {
    if(overlayOff||!infoPointer||!replacement)return 0;
    auto info=static_cast<const VkPresentInfoKHR*>(infoPointer);
    if(info->swapchainCount<1||!info->pSwapchains||!info->pImageIndices)return 0;
    std::lock_guard<std::mutex> guard(overlayLock);
    auto chain=overlaySwapchains.find(reinterpret_cast<uint64_t>(info->pSwapchains[0]));
    auto q=overlayQueues.find(static_cast<VkQueue>(queue));
    if(chain==overlaySwapchains.end()||q==overlayQueues.end())return 0;
    auto& s=chain->second;
    auto dev=overlayDevices.find(s.device);
    if(dev==overlayDevices.end())return 0;
    auto& d=dev->second;
    uint32_t index=info->pImageIndices[0];
    if(index>=s.images.size())return 0;
    // Frames per second over the last half second or more.
    static auto since=std::chrono::steady_clock::now();static unsigned frames=0;static double fps=0;
    ++frames;
    auto now=std::chrono::steady_clock::now();double elapsed=std::chrono::duration<double>(now-since).count();
    if(elapsed>=0.5){fps=frames/elapsed;frames=0;since=now;}
    // The text, drawn again only when it changes.
    char fpsText[32],memoryText[32];
    std::snprintf(fpsText,sizeof fpsText,"FPS %.1f",fps);
    double used=double(overlayUsed.load())/(1u<<30),total=double(overlayTotal.load())/(1u<<30);
    if(total>0)std::snprintf(memoryText,sizeof memoryText,"MEM %.2f/%.2f GB",used,total);
    else std::snprintf(memoryText,sizeof memoryText,"MEM -");
    std::string lines[PanelLines]={fpsText,memoryText};
    lastSwapchain=reinterpret_cast<uint64_t>(info->pSwapchains[0]);lastQueue=static_cast<VkQueue>(queue);lastPresent=now;
    // The file browser, while one is open, covers the picture instead of the panel.
    if(prepareBrowser(d,s)) {
        if(!copyToImage(d,s,q->second.second,index,static_cast<VkQueue>(queue),info->waitSemaphoreCount,info->pWaitSemaphores,
                        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,s.browserBuffer,0,0,s.extent.width,s.extent.height))return 0;
        *replacement=reinterpret_cast<uint64_t>(s.perImage[index].done);
        return 1;
    }
    if(lines[0]+lines[1]!=s.shown) {
        uint8_t colors[PanelLines][3]={{255,255,255},{255,255,255}};
        if(fps<30){colors[0][0]=255;colors[0][1]=80;colors[0][2]=80;}
        else if(fps<55){colors[0][0]=255;colors[0][1]=210;colors[0][2]=60;}
        else{colors[0][0]=110;colors[0][1]=230;colors[0][2]=110;}
        if(total>0&&used>total-0.75){colors[1][0]=255;colors[1][1]=80;colors[1][2]=80;}
        else if(total>0&&used>total-2){colors[1][0]=255;colors[1][1]=210;colors[1][2]=60;}
        drawPanel(s,lines,colors);s.shown=lines[0]+lines[1];
    }
    if(!copyToImage(d,s,q->second.second,index,static_cast<VkQueue>(queue),info->waitSemaphoreCount,info->pWaitSemaphores,
                    VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,s.buffer,s.x,s.y,s.width,s.height))return 0;
    static bool first=true;
    if(first){first=false;log("Overlay: primeiro quadro com o painel (imagem "+std::to_string(index)+")");}
    *replacement=reinterpret_cast<uint64_t>(s.perImage[index].done);
    return 1;
}
namespace azimuth::win32 {
// While the engine waits for the dialog it presents nothing: the browser is
// put on the last swap chain it used, through the driver directly, once it
// has been 100 ms without a present of its own.
void overlayPresentBrowser() {
    std::lock_guard<std::mutex> guard(overlayLock);
    if(overlayOff||!lastSwapchain||!lastQueue)return;
    if(std::chrono::steady_clock::now()-lastPresent<std::chrono::milliseconds(100))return;
    auto chain=overlaySwapchains.find(lastSwapchain);auto q=overlayQueues.find(lastQueue);
    if(chain==overlaySwapchains.end()||q==overlayQueues.end())return;
    auto& s=chain->second;
    auto dev=overlayDevices.find(s.device);
    if(dev==overlayDevices.end())return;
    auto& d=dev->second;
    if(!d.acquire||!d.present||!prepareBrowser(d,s))return;
    if(!s.acquired) {
        VkFenceCreateInfo fence{};fence.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if(d.createFence(d.device,&fence,nullptr,&s.acquired)<0){s.acquired=VK_NULL_HANDLE;return;}
    }
    auto handle=reinterpret_cast<VkSwapchainKHR>(lastSwapchain);
    uint32_t index=0;
    auto got=d.acquire(d.device,handle,100000000ull,VK_NULL_HANDLE,s.acquired,&index);
    if(got!=VK_SUCCESS&&got!=VK_SUBOPTIMAL_KHR){static unsigned said=0;if(said++<5)log("Navegador de arquivos: vkAcquireNextImageKHR "+std::to_string(int(got)));return;}
    d.waitForFences(d.device,1,&s.acquired,VK_TRUE,1000000000ull);d.resetFences(d.device,1,&s.acquired);
    if(index>=s.images.size())return;
    if(!copyToImage(d,s,q->second.second,index,lastQueue,0,nullptr,VK_IMAGE_LAYOUT_UNDEFINED,s.browserBuffer,0,0,s.extent.width,s.extent.height))return;
    VkPresentInfoKHR present{};present.sType=VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount=1;present.pWaitSemaphores=&s.perImage[index].done;
    present.swapchainCount=1;present.pSwapchains=&handle;present.pImageIndices=&index;
    auto shown=d.present(lastQueue,&present);
    static bool first=true;
    if(first){first=false;log("Navegador de arquivos: apresentado pelo host (imagem "+std::to_string(index)+", "+std::to_string(int(shown))+")");}
}
}
