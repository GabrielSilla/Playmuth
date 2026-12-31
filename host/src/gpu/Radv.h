#pragma once
#include <cstdint>

// The Vulkan driver behind the host's vulkan-1.dll: on the PS5 the RADV
// module shipped in the title folder (radv/, title 1.27), loaded the way GPU probe 0.20-0.22
// validated it (titles 0.14-0.17); on Linux the system's Vulkan loader.
namespace azimuth::gpu {
// The driver's vkGetInstanceProcAddr (System V), loaded on the first call and
// kept loaded until the process ends; null, with the reason logged, when
// there is no driver (a payload, a missing or unknown module).
void* driverInstanceProcAddr();
// Device memory alive through vkAllocateMemory, its peak, its largest
// allocations and the failures (Vulkan.cpp, title 1.57).
struct VulkanMemoryStats {
    uint64_t liveBytes=0,liveCount=0,peakBytes=0,largestLive=0,failures=0,lastFailedSize=0;
    uint64_t typeBytes[32]{};
    uint64_t allocatedSince=0,freedSince=0;   // since the last stats call
    uint64_t outOfMemory=0,retries=0,recovered=0,releasedBytes=0,maxRecoveryUs=0;
};
VulkanMemoryStats vulkanMemoryStats();
}
