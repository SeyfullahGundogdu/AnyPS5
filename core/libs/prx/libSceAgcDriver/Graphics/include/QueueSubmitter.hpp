#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_QUEUESUBMITTER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_GRAPHICS_INCLUDE_QUEUESUBMITTER_HPP

#include <vulkan/vulkan.h>
#include <cstdint>

namespace AgcDriver::Graphics::QueueSubmitter {

struct Job {
    PFN_vkQueueSubmit submit = nullptr;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore wait = VK_NULL_HANDLE;
    std::uint64_t waitValue = 0;
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkSemaphore signal = VK_NULL_HANDLE;
    std::uint64_t signalValue = 0;
};

bool Enabled();
void Enqueue(const Job& job);
void Drain();
std::uint64_t Submitted();

}

#endif
