#pragma once
#include <stdint.h>

// The host's vulkan-1.dll: Vulkan commands with the Windows x64 convention,
// for Windows modules such as vkd3d-proton (vulkan_abi.c, compiled like
// guest_abi.c). Each adapter calls the driver's System V function stored in
// its slot; the host fills the slot when the command is resolved (Vulkan.cpp).
#ifdef __cplusplus
extern "C" {
#endif
// One per command, ending with a null entry. `driver` is the
// slot for the driver's function; null for the commands the host writes
// itself (procedure lookup and extension lists), whose `adapter` calls the host.
typedef struct {const char* name;const void* adapter;void** driver;} GuestVulkanCommand;
extern const GuestVulkanCommand guestVulkanCommands[];

// System V side, in the host (Vulkan.cpp).
// A VkAllocationCallbacks the caller passed: its callbacks use the Windows
// convention, so the driver gets null (its own allocation) instead.
const void* hostVulkanAllocator(const void* allocator);
// A negative VkResult from the driver, logged once per command and result.
void hostVulkanError(const char* command,int32_t result);
// Device memory for the memory report (Vulkan.cpp, title 1.57).
void hostVulkanMemoryAllocated(uint64_t memory,uint64_t size,uint32_t type);
void hostVulkanMemoryFreed(uint64_t memory);
void hostVulkanMemoryFailed(uint64_t size,uint32_t type,int32_t result);
typedef struct {uint64_t startUs,largestBefore,released;} VulkanRecovery;
void hostVulkanReleaseCache(uint64_t requested,VulkanRecovery* recovery);
void hostVulkanReportRecovery(const VulkanRecovery* recovery,uint64_t requested,uint32_t type,int32_t result);
// vkCreateInstance without the extensions the host provides itself.
int32_t hostVulkanCreateInstance(const void* info,void* instance);
// VK_KHR_win32_surface: a surface for a window of the host.
int32_t hostVulkanCreateWin32Surface(void* instance,const void* info,uint64_t* surface);
uint32_t hostVulkanWin32PresentationSupport(void* physicalDevice,uint32_t family);
// vkEnumerate{Instance,Device}ExtensionProperties without hidden extensions.
int32_t hostVulkanInstanceExtensions(const char* layer,uint32_t* count,void* properties);
int32_t hostVulkanDeviceExtensions(void* physicalDevice,const char* layer,uint32_t* count,void* properties);
// The on-screen overlay of frame rate and memory (Vulkan.cpp, title 1.61):
// the devices, queues and swap chains it draws on, and the present it draws
// before. hostOverlayPresent returns 1 with `replacement` set to the
// semaphore the present must wait on instead of the caller's.
void hostOverlayDevice(void* physicalDevice,void* device);
void hostOverlayQueue(void* device,uint32_t family,void* queue);
void hostOverlaySwapchain(void* device,uint64_t swapchain,const void* info,int32_t transferAdded);
void hostOverlaySwapchainDestroyed(void* device,uint64_t swapchain);
int32_t hostOverlayPresent(void* queue,const void* info,uint64_t* replacement);
#ifdef __cplusplus
}
#endif
