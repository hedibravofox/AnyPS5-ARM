#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALARGUMENTS_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALARGUMENTS_HPP

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <string>

namespace AgcDriver::Metal {

enum class ArgumentSlices { Off, On, Verify };

ArgumentSlices ArgumentSliceMode();
void NoteDevice(VkDevice device, bool alive);
bool OwnsDevice(VkDevice device);

struct ArgumentChunk;

struct ArgumentSlice {
    std::shared_ptr<ArgumentChunk> chunk;
    std::uint64_t offset = 0;
    std::uint64_t* slots = nullptr;
    std::uint32_t* sizes = nullptr;
    std::uint32_t count = 0;
    const void* layout = nullptr;
    explicit operator bool() const { return chunk != nullptr; }
};

ArgumentSlice CopyArguments(VkDevice device, VkDescriptorSetLayout layout, VkDescriptorSet source, std::uint32_t variableCount);
void WriteArguments(ArgumentSlice& slice, const VkWriteDescriptorSet& write);
void BindArguments(VkCommandBuffer commands, VkPipelineBindPoint point, std::uint32_t index, const ArgumentSlice& slice);
std::string ArgumentDifference(const ArgumentSlice& slice, VkDescriptorSet set);
std::string ArgumentDifference(const ArgumentSlice& slice, const ArgumentSlice& other);

}

#endif
