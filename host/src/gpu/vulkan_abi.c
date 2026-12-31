// Vulkan with the Windows x64 calling convention: the host's vulkan-1.dll.
// Compiled for x86_64-pc-freebsd like guest_abi.c, for the same reason (the
// PS5 target rejects ms_abi); it calls only the driver through the slots the
// host fills and this project's own functions. vulkan_commands.inc is
// generated from vulkan_core.h by host/tools/gen_vulkan_commands.py.
//
// Each adapter is a plain call: the compiler moves the arguments from the
// Windows registers and stack to the System V ones. No Vulkan command passes
// a structure by value; structure fields keep one layout on both sides. The
// adapters skip hostGate: Vulkan calls return without waiting on the engine.
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include "VulkanAbi.h"

#define VK_COMMAND(ret,name,params,args) \
    static PFN_##name driver_##name; \
    static __attribute__((ms_abi)) ret ms_##name params {return driver_##name args;}
// A driver failure is logged once per command and result: vkd3d-proton turns
// it into a bare HRESULT (title 0.22: E_OUTOFMEMORY from D3D12CreateDevice).
#define VK_RESULT_COMMAND(ret,name,params,args) \
    static PFN_##name driver_##name; \
    static __attribute__((ms_abi)) ret ms_##name params { \
        ret result=driver_##name args; \
        if((int32_t)result<0)hostVulkanError(#name,(int32_t)result); \
        return result; \
    }
#include "vulkan_commands.inc"
#undef VK_COMMAND
#undef VK_RESULT_COMMAND

// Device memory counted for the memory report (title 1.57): these two take
// the place of the generated adapters (listed first in the table below) and
// share their driver slots.
static __attribute__((ms_abi)) VkResult ms_countedAllocateMemory(VkDevice device,const VkMemoryAllocateInfo* info,
                                                                 const VkAllocationCallbacks* allocator,VkDeviceMemory* memory) {
    const VkAllocationCallbacks* callbacks=hostVulkanAllocator(allocator);
    VkResult result=driver_vkAllocateMemory(device,info,callbacks,memory);
    if(result==VK_ERROR_OUT_OF_DEVICE_MEMORY && info) {
        VulkanRecovery recovery;
        hostVulkanReleaseCache(info->allocationSize,&recovery);
        if(recovery.released)result=driver_vkAllocateMemory(device,info,callbacks,memory);
        hostVulkanReportRecovery(&recovery,info->allocationSize,info->memoryTypeIndex,result);
    }
    if(result>=0&&info&&memory)hostVulkanMemoryAllocated((uint64_t)(uintptr_t)*memory,info->allocationSize,info->memoryTypeIndex);
    else if(result<0) {
        hostVulkanError("vkAllocateMemory",(int32_t)result);
        hostVulkanMemoryFailed(info?info->allocationSize:0,info?info->memoryTypeIndex:0,(int32_t)result);
    }
    return result;
}
static __attribute__((ms_abi)) void ms_countedFreeMemory(VkDevice device,VkDeviceMemory memory,const VkAllocationCallbacks* allocator) {
    // Forgotten first: once freed, the driver may give the handle to another allocation.
    if(memory)hostVulkanMemoryFreed((uint64_t)(uintptr_t)memory);
    driver_vkFreeMemory(device,memory,hostVulkanAllocator(allocator));
}

// The overlay (title 1.61): these also take the place of generated adapters
// and share their driver slots.
static __attribute__((ms_abi)) VkResult ms_overlayCreateDevice(VkPhysicalDevice physicalDevice,const VkDeviceCreateInfo* info,
                                                               const VkAllocationCallbacks* allocator,VkDevice* device) {
    VkResult result=driver_vkCreateDevice(physicalDevice,info,hostVulkanAllocator(allocator),device);
    if(result>=0&&device)hostOverlayDevice(physicalDevice,*device);
    else if(result<0)hostVulkanError("vkCreateDevice",(int32_t)result);
    return result;
}
static __attribute__((ms_abi)) void ms_overlayGetDeviceQueue(VkDevice device,uint32_t family,uint32_t index,VkQueue* queue) {
    driver_vkGetDeviceQueue(device,family,index,queue);
    if(queue&&*queue)hostOverlayQueue(device,family,*queue);
}
static __attribute__((ms_abi)) void ms_overlayGetDeviceQueue2(VkDevice device,const VkDeviceQueueInfo2* info,VkQueue* queue) {
    driver_vkGetDeviceQueue2(device,info,queue);
    if(info&&queue&&*queue)hostOverlayQueue(device,info->queueFamilyIndex,*queue);
}
// The swap chain's images also take transfer writes, so the overlay can be
// copied into them; created as asked if the driver refuses that.
static __attribute__((ms_abi)) VkResult ms_overlayCreateSwapchainKHR(VkDevice device,const VkSwapchainCreateInfoKHR* info,
                                                                     const VkAllocationCallbacks* allocator,VkSwapchainKHR* swapchain) {
    VkResult result=VK_ERROR_INITIALIZATION_FAILED;int32_t added=0;
    if(info&&!(info->imageUsage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        VkSwapchainCreateInfoKHR copy=*info;copy.imageUsage|=VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        result=driver_vkCreateSwapchainKHR(device,&copy,hostVulkanAllocator(allocator),swapchain);
        added=result>=0;
    }
    if(!added)result=driver_vkCreateSwapchainKHR(device,info,hostVulkanAllocator(allocator),swapchain);
    if(result>=0&&swapchain)hostOverlaySwapchain(device,(uint64_t)*swapchain,info,added||(info&&(info->imageUsage&VK_IMAGE_USAGE_TRANSFER_DST_BIT)));
    else if(result<0)hostVulkanError("vkCreateSwapchainKHR",(int32_t)result);
    return result;
}
static __attribute__((ms_abi)) void ms_overlayDestroySwapchainKHR(VkDevice device,VkSwapchainKHR swapchain,const VkAllocationCallbacks* allocator) {
    if(swapchain)hostOverlaySwapchainDestroyed(device,(uint64_t)swapchain);
    driver_vkDestroySwapchainKHR(device,swapchain,hostVulkanAllocator(allocator));
}
static __attribute__((ms_abi)) VkResult ms_overlayQueuePresentKHR(VkQueue queue,const VkPresentInfoKHR* info) {
    VkPresentInfoKHR copy;uint64_t replacement=0;
    if(info&&hostOverlayPresent(queue,info,&replacement)) {
        copy=*info;copy.waitSemaphoreCount=1;copy.pWaitSemaphores=(const VkSemaphore*)&replacement;
        info=&copy;
    }
    VkResult result=driver_vkQueuePresentKHR(queue,info);
    if(result<0)hostVulkanError("vkQueuePresentKHR",(int32_t)result);
    return result;
}

static __attribute__((ms_abi)) VkResult ms_vkCreateInstance(
    const VkInstanceCreateInfo* info,const VkAllocationCallbacks* allocator,VkInstance* instance) {
    hostVulkanAllocator(allocator);
    return (VkResult)hostVulkanCreateInstance(info,instance);
}
// VK_KHR_win32_surface (vulkan_win32.h), which the host offers itself: the
// create info is passed as it is (HINSTANCE, HWND after the header).
static __attribute__((ms_abi)) VkResult ms_vkCreateWin32SurfaceKHR(
    VkInstance instance,const void* info,const VkAllocationCallbacks* allocator,VkSurfaceKHR* surface) {
    hostVulkanAllocator(allocator);
    return (VkResult)hostVulkanCreateWin32Surface(instance,info,(uint64_t*)surface);
}
static __attribute__((ms_abi)) VkBool32 ms_vkGetPhysicalDeviceWin32PresentationSupportKHR(VkPhysicalDevice physicalDevice,uint32_t family) {
    return hostVulkanWin32PresentationSupport(physicalDevice,family);
}
static __attribute__((ms_abi)) VkResult ms_vkEnumerateInstanceExtensionProperties(
    const char* layer,uint32_t* count,VkExtensionProperties* properties) {
    return (VkResult)hostVulkanInstanceExtensions(layer,count,properties);
}
static __attribute__((ms_abi)) VkResult ms_vkEnumerateDeviceExtensionProperties(
    VkPhysicalDevice physicalDevice,const char* layer,uint32_t* count,VkExtensionProperties* properties) {
    return (VkResult)hostVulkanDeviceExtensions(physicalDevice,layer,count,properties);
}

// The host indexes this table by name on first use.
#define VK_COMMAND(ret,name,params,args) {#name,(const void*)&ms_##name,(void**)&driver_##name},
#define VK_RESULT_COMMAND(ret,name,params,args) {#name,(const void*)&ms_##name,(void**)&driver_##name},
const GuestVulkanCommand guestVulkanCommands[]={
    {"vkAllocateMemory",(const void*)&ms_countedAllocateMemory,(void**)&driver_vkAllocateMemory},
    {"vkFreeMemory",(const void*)&ms_countedFreeMemory,(void**)&driver_vkFreeMemory},
    {"vkCreateDevice",(const void*)&ms_overlayCreateDevice,(void**)&driver_vkCreateDevice},
    {"vkGetDeviceQueue",(const void*)&ms_overlayGetDeviceQueue,(void**)&driver_vkGetDeviceQueue},
    {"vkGetDeviceQueue2",(const void*)&ms_overlayGetDeviceQueue2,(void**)&driver_vkGetDeviceQueue2},
    {"vkCreateSwapchainKHR",(const void*)&ms_overlayCreateSwapchainKHR,(void**)&driver_vkCreateSwapchainKHR},
    {"vkDestroySwapchainKHR",(const void*)&ms_overlayDestroySwapchainKHR,(void**)&driver_vkDestroySwapchainKHR},
    {"vkQueuePresentKHR",(const void*)&ms_overlayQueuePresentKHR,(void**)&driver_vkQueuePresentKHR},
#include "vulkan_commands.inc"
    {"vkCreateInstance",(const void*)&ms_vkCreateInstance,0},
    {"vkCreateWin32SurfaceKHR",(const void*)&ms_vkCreateWin32SurfaceKHR,0},
    {"vkGetPhysicalDeviceWin32PresentationSupportKHR",(const void*)&ms_vkGetPhysicalDeviceWin32PresentationSupportKHR,0},
    {"vkEnumerateDeviceExtensionProperties",(const void*)&ms_vkEnumerateDeviceExtensionProperties,0},
    {"vkEnumerateInstanceExtensionProperties",(const void*)&ms_vkEnumerateInstanceExtensionProperties,0},
    {0,0,0}
};
#undef VK_COMMAND
#undef VK_RESULT_COMMAND
