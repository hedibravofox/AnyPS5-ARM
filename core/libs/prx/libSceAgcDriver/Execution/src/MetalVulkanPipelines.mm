#include "prx/libSceAgcDriver/Graphics/include/EmptySlots.hpp"
#include "Recompiler.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalDevice.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalCompileBudget.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalMslModule.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalShaderCache.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalVulkanObjects.hpp"
#include "ShaderCacheDirectory.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace AgcDriver::Metal {

const ShaderBinding* SetLayout::Find(std::uint32_t binding) const {
    const auto found = std::lower_bound(bindings.begin(), bindings.end(), binding, [](const ShaderBinding& item, std::uint32_t wanted) { return item.binding < wanted; });
    return found != bindings.end() && found->binding == binding ? &*found : nullptr;
}

static std::uint32_t LanguageMinor() {
    if (@available(macOS 15.0, *)) return 2;
    return 1;
}

static MTLCompileOptions* LibraryOptions() {
    MTLCompileOptions* options = [MTLCompileOptions new];
    if (@available(macOS 15.0, *)) {
        options.languageVersion = MTLLanguageVersion3_2;
    } else {
        options.languageVersion = MTLLanguageVersion3_1;
    }
    options.mathMode = MTLMathModeSafe;
    options.mathFloatingPointFunctions = MTLMathFloatingPointFunctionsPrecise;
    return options;
}

id<MTLLibrary> CompileLibrary(Device& device, const std::string& original, const std::string& name) {
    const auto source = device.loopGuard.rounds == 0 ? original : device.loopGuard.Guard(original, name);
    {
        std::lock_guard lock(device.libraryMutex);
        if (const auto found = device.libraries.find(source); found != device.libraries.end()) return found->second;
    }
    MTLCompileOptions* options = LibraryOptions();
    NSError* error = nil;
    id<MTLLibrary> library = BuildWithRetry(device.compileBudget, source.size(), error, [&] { return [device.metal newLibraryWithSource:[NSString stringWithUTF8String:source.c_str()] options:options error:&error]; });
    if (library == nil) throw std::runtime_error("Metal backend: MSL compilation of " + std::to_string(source.size()) + " bytes failed: " + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    std::lock_guard lock(device.libraryMutex);
    return device.libraries.emplace(source, library).first->second;
}

namespace {

VkResult VKAPI_CALL CreateShaderModule(VkDevice, const VkShaderModuleCreateInfo* info, const VkAllocationCallbacks*, VkShaderModule* result) {
    auto module = std::make_unique<ShaderModule>();
    module->words.assign(info->pCode, info->pCode + info->codeSize / sizeof(std::uint32_t));
    *result = To<VkShaderModule>(module.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyShaderModule(VkDevice, VkShaderModule module, const VkAllocationCallbacks*) {
    delete As<ShaderModule>(module);
}

VkResult VKAPI_CALL CreateDescriptorSetLayout(VkDevice, const VkDescriptorSetLayoutCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorSetLayout* result) {
    auto layout = std::make_shared<SetLayout>();
    layout->push = (info->flags & VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR) != 0;
    const auto* flags = FindIn<VkDescriptorSetLayoutBindingFlagsCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    std::vector<std::pair<std::uint32_t, std::vector<std::uint64_t>>> immutable;
    for (std::uint32_t i = 0; i < info->bindingCount; ++i) {
        const auto& binding = info->pBindings[i];
        ShaderBinding added;
        added.binding = binding.binding;
        added.count = binding.descriptorCount;
        added.type = binding.descriptorType;
        if (binding.pImmutableSamplers != nullptr && (binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER || binding.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)) {
            added.immutable = true;
            std::vector<std::uint64_t> samplers;
            for (std::uint32_t j = 0; j < binding.descriptorCount; ++j) samplers.push_back(SamplerDescriptor(binding.pImmutableSamplers[j]));
            immutable.emplace_back(binding.binding, std::move(samplers));
        }
        layout->bindings.push_back(added);
        if (flags != nullptr && i < flags->bindingCount && (flags->pBindingFlags[i] & VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT) != 0) layout->variable = true;
    }
    std::sort(layout->bindings.begin(), layout->bindings.end(), [](const ShaderBinding& left, const ShaderBinding& right) { return left.binding < right.binding; });
    for (auto& binding : layout->bindings) {
        if (layout->variable && &binding == &layout->bindings.back()) layout->sizesSlot = layout->slots++;
        binding.slot = layout->slots;
        layout->slots += DescriptorSlots(binding.type, binding.count);
        if (binding.type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER || binding.type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER) layout->buffers = true;
    }
    if (!layout->variable || layout->bindings.empty()) layout->sizesSlot = layout->slots++;
    for (const auto& [number, samplers] : immutable) {
        const auto* binding = layout->Find(number);
        const auto first = binding->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ? binding->slot + binding->count : binding->slot;
        for (std::uint32_t j = 0; j < samplers.size(); ++j) layout->immutable.emplace_back(first + j, samplers[j]);
    }
    auto handle = std::make_unique<SetLayoutHandle>();
    handle->layout = std::move(layout);
    *result = To<VkDescriptorSetLayout>(handle.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyDescriptorSetLayout(VkDevice, VkDescriptorSetLayout layout, const VkAllocationCallbacks*) {
    delete As<SetLayoutHandle>(layout);
}

void VKAPI_CALL GetDescriptorSetLayoutSupport(VkDevice, const VkDescriptorSetLayoutCreateInfo* info, VkDescriptorSetLayoutSupport* support) {
    support->supported = VK_TRUE;
    for (std::uint32_t i = 0; i < info->bindingCount; ++i) {
        if (info->pBindings[i].pImmutableSamplers != nullptr) support->supported = VK_FALSE;
    }
    if (auto* variable = FindOut<VkDescriptorSetVariableDescriptorCountLayoutSupport>(support->pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_LAYOUT_SUPPORT)) variable->maxVariableDescriptorCount = 1u << 20u;
}

VkResult VKAPI_CALL CreatePipelineLayout(VkDevice, const VkPipelineLayoutCreateInfo* info, const VkAllocationCallbacks*, VkPipelineLayout* result) {
    if (info->setLayoutCount > MaxDescriptorSets) return VK_ERROR_INITIALIZATION_FAILED;
    auto layout = std::make_unique<PipelineLayout>();
    for (std::uint32_t i = 0; i < info->setLayoutCount; ++i) {
        layout->sets.push_back(info->pSetLayouts[i] == VK_NULL_HANDLE ? SetLayout{} : *As<SetLayoutHandle>(info->pSetLayouts[i])->layout);
        for (auto& binding : layout->sets.back().bindings) binding.set = i;
    }
    for (std::uint32_t i = 0; i < info->pushConstantRangeCount; ++i) {
        layout->pushBytes = std::max(layout->pushBytes, info->pPushConstantRanges[i].offset + info->pPushConstantRanges[i].size);
    }
    *result = To<VkPipelineLayout>(layout.release());
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyPipelineLayout(VkDevice, VkPipelineLayout layout, const VkAllocationCallbacks*) {
    delete As<PipelineLayout>(layout);
}

struct PipelineCache {};

VkResult VKAPI_CALL CreatePipelineCache(VkDevice, const VkPipelineCacheCreateInfo*, const VkAllocationCallbacks*, VkPipelineCache* result) {
    *result = To<VkPipelineCache>(new PipelineCache);
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyPipelineCache(VkDevice, VkPipelineCache cache, const VkAllocationCallbacks*) {
    delete As<PipelineCache>(cache);
}

VkResult VKAPI_CALL GetPipelineCacheData(VkDevice, VkPipelineCache, std::size_t* size, void*) {
    *size = 0;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL MergePipelineCaches(VkDevice, VkPipelineCache, std::uint32_t, const VkPipelineCache*) {
    return VK_SUCCESS;
}

}

ShaderRequest RequestFor(const VkPipelineShaderStageCreateInfo& stage, const PipelineLayout& layout) {
    if (stage.module == VK_NULL_HANDLE) throw MetalUnsupported("Metal backend: shader stages without a module are not implemented");
    ShaderRequest request;
    request.spirv = As<ShaderModule>(stage.module)->words;
    request.entryPoint = stage.pName;
    request.stage = stage.stage;
    request.setCount = static_cast<std::uint32_t>(layout.sets.size());
    request.specialization = stage.pSpecializationInfo;
    request.languageMinor = LanguageMinor();
    request.fixedSubgroupSize = (stage.flags & VK_PIPELINE_SHADER_STAGE_CREATE_ALLOW_VARYING_SUBGROUP_SIZE_BIT) != 0 ? 0u : 32u;
    for (const auto& set : layout.sets) {
        request.bindings.insert(request.bindings.end(), set.bindings.begin(), set.bindings.end());
        request.sizeSlots.push_back(set.sizesSlot);
    }
    return request;
}

static const char* StageText(VkShaderStageFlagBits stage) {
    switch (stage) {
    case VK_SHADER_STAGE_VERTEX_BIT: return "vertex";
    case VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT: return "tessellation control";
    case VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT: return "tessellation evaluation";
    case VK_SHADER_STAGE_FRAGMENT_BIT: return "pixel";
    case VK_SHADER_STAGE_COMPUTE_BIT: return "compute";
    case VK_SHADER_STAGE_MESH_BIT_EXT: return "mesh";
    default: return "other";
    }
}

static std::string ProgramName(const ShaderRequest& request, const std::string& source) {
    const auto hash = ShaderRecompiler::HashBytes<2>(std::as_bytes(std::span(source.data(), source.size())), {0x4c4f4f50ull, 0x47554152ull});
    char text[128];
    if (const auto address = ProgramAddressScope::Current(); address != 0) std::snprintf(text, sizeof(text), "%s program 0x%llx, text %016llx", StageText(request.stage), static_cast<unsigned long long>(address), static_cast<unsigned long long>(hash[0]));
    else std::snprintf(text, sizeof(text), "%s program of unknown address, text %016llx", StageText(request.stage), static_cast<unsigned long long>(hash[0]));
    return text;
}

static id<MTLFunction> FunctionOf(Device& device, const ShaderRequest& request, const ShaderTranslation& translation) {
    const bool limited = device.loopGuard.rounds != 0;
    const auto key = device.store.directory.empty() || limited ? std::string() : LibraryStoreKey(translation.source, LibraryOptions());
    id<MTLFunction> function = key.empty() ? nil : StoredFunction(device.store, device.metal, key);
    if (function != nil) return function;
    id<MTLLibrary> library = CompileLibrary(device, translation.source, limited ? ProgramName(request, translation.source) : std::string());
    NSError* error = nil;
    function = [library newFunctionWithName:[NSString stringWithUTF8String:translation.entryPoint.c_str()] constantValues:[MTLFunctionConstantValues new] error:&error];
    if (function == nil) throw std::runtime_error(std::string("Metal backend: the translated entry point is missing: ") + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
    if (!key.empty()) NoteCompiledFunction(device.store, function, key);
    return function;
}

id<MTLFunction> TranslatedFunction(Device& device, const ShaderRequest& request, MTLSize* workgroup, std::size_t* sourceBytes) {
    const bool written = IsMslModule(request.spirv);
    auto translation = written ? MslModuleTranslation(request, true) : CachedTranslation(request);
    id<MTLFunction> function = nil;
    try {
        function = FunctionOf(device, request, translation);
    } catch (const std::runtime_error& error) {
        const auto missing = written ? Graphics::MissingSlotBindings(error.what()) : std::vector<std::uint32_t>{};
        if (missing.empty()) throw;
        if (!Graphics::LogsEmptySlots()) {
            std::string text = "Metal backend: " + ProgramName(request, translation.source) + " reads slots its binding list lacks:";
            for (const auto binding : missing) text += " " + std::to_string(binding);
            throw std::runtime_error(text);
        }
        const auto program = ShaderRecompiler::SharedSpirv(std::vector<std::uint32_t>(request.spirv.begin(), request.spirv.end())).ContentHash().low;
        for (const auto binding : missing) Graphics::NoteEmptySlot({Graphics::EmptySlotKind::Missing, StageText(request.stage), "slot", 0u, program, binding, 0u}, {});
        translation = MslModuleTranslation(request);
        function = FunctionOf(device, request, translation);
    }
    if (sourceBytes != nullptr) *sourceBytes = translation.source.size();
    if (workgroup != nullptr) *workgroup = MTLSizeMake(translation.workgroup[0], translation.workgroup[1], translation.workgroup[2]);
    return function;
}

namespace {

VkResult VKAPI_CALL CreateComputePipelines(VkDevice device, VkPipelineCache, std::uint32_t count, const VkComputePipelineCreateInfo* infos, const VkAllocationCallbacks*, VkPipeline* pipelines) {
    const AutoreleaseScope released;
    auto& owner = *As<Device>(device);
    std::fill_n(pipelines, count, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& info = infos[i];
        MTLSize workgroup{1, 1, 1};
        std::size_t sourceBytes = 0;
        id<MTLFunction> function = TranslatedFunction(owner, RequestFor(info.stage, *As<PipelineLayout>(info.layout)), &workgroup, &sourceBytes);
        MTLComputePipelineDescriptor* descriptor = [MTLComputePipelineDescriptor new];
        descriptor.computeFunction = function;
        descriptor.maxTotalThreadsPerThreadgroup = workgroup.width * workgroup.height * workgroup.depth;
        NSError* error = nil;
        auto pipeline = std::make_unique<Pipeline>();
        pipeline->bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
        pipeline->compute = BuildWithRetry(owner.compileBudget, sourceBytes, error, [&] { return ArchivedComputePipeline(owner.pipelines, owner.metal, descriptor, MTLPipelineOptionNone, nil, &error); });
        if (pipeline->compute == nil) throw std::runtime_error("Metal backend: compute pipeline creation from " + std::to_string(sourceBytes) + " source bytes failed: " + (error != nil ? error.localizedDescription.UTF8String : "unknown error"));
        HarvestLibraries(owner.store, owner.metal, descriptor);
        const auto threads = workgroup.width * workgroup.height * workgroup.depth;
        if (threads == 0 || pipeline->compute.maxTotalThreadsPerThreadgroup < threads) throw std::runtime_error("Metal backend: a compute pipeline runs " + std::to_string(pipeline->compute.maxTotalThreadsPerThreadgroup) + " threads per threadgroup, not its workgroup of " + std::to_string(threads));
        pipeline->workgroup = workgroup;
        pipelines[i] = To<VkPipeline>(pipeline.release());
    }
    return VK_SUCCESS;
}

void VKAPI_CALL DestroyPipeline(VkDevice device, VkPipeline pipeline, const VkAllocationCallbacks*) {
    if (pipeline == VK_NULL_HANDLE) return;
    auto* owned = As<Pipeline>(pipeline);
    As<Device>(device)->queue->Enqueue({[owned] { delete owned; }, nullptr});
}

VkResult VKAPI_CALL CreateDescriptorPool(VkDevice device, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorPool* result) {
    NSUInteger slots = 0;
    for (std::uint32_t i = 0; i < info->poolSizeCount; ++i) slots += DescriptorSlots(info->pPoolSizes[i].type, info->pPoolSizes[i].descriptorCount);
    auto pool = std::make_unique<DescriptorPool>();
    pool->capacity = std::max<NSUInteger>(slots * (sizeof(std::uint64_t) + sizeof(std::uint32_t)) + info->maxSets * (ResourceAlignment + sizeof(std::uint64_t) + sizeof(std::uint32_t)), ResourceAlignment);
    pool->freeable = (info->flags & VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT) != 0;
    auto& owner = *As<Device>(device);
    pool->storage = [owner.metal newBufferWithLength:pool->capacity options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
    if (pool->storage == nil) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    pool->contents = static_cast<std::byte*>(pool->storage.contents);
    owner.MakeResident(pool->storage);
    *result = To<VkDescriptorPool>(pool.release());
    return VK_SUCCESS;
}

void ReleaseSets(DescriptorPool& pool) {
    for (auto* set : pool.sets) delete set;
    pool.sets.clear();
    pool.released.clear();
    pool.used = 0;
}

void VKAPI_CALL DestroyDescriptorPool(VkDevice device, VkDescriptorPool pool, const VkAllocationCallbacks*) {
    if (pool == VK_NULL_HANDLE) return;
    auto* owned = As<DescriptorPool>(pool);
    ReleaseSets(*owned);
    As<Device>(device)->Evict(owned->storage);
    delete owned;
}

VkResult VKAPI_CALL ResetDescriptorPool(VkDevice, VkDescriptorPool pool, VkDescriptorPoolResetFlags) {
    ReleaseSets(*As<DescriptorPool>(pool));
    return VK_SUCCESS;
}

VkResult VKAPI_CALL AllocateDescriptorSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* sets) {
    auto& pool = *As<DescriptorPool>(info->descriptorPool);
    const auto* variable = FindIn<VkDescriptorSetVariableDescriptorCountAllocateInfo>(info->pNext, VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO);
    std::fill_n(sets, info->descriptorSetCount, VK_NULL_HANDLE);
    for (std::uint32_t i = 0; i < info->descriptorSetCount; ++i) {
        const auto& layout = As<SetLayoutHandle>(info->pSetLayouts[i])->layout;
        auto set = std::make_unique<DescriptorSet>();
        set->pool = &pool;
        set->layout = layout;
        NSUInteger slots = layout->slots;
        if (layout->variable && variable != nullptr && i < variable->descriptorSetCount && !layout->bindings.empty() && layout->bindings.back().type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            const auto& last = layout->bindings.back();
            slots = last.slot + DescriptorSlots(last.type, variable->pDescriptorCounts[i]);
        }
        set->bytes = std::max<NSUInteger>(slots * sizeof(std::uint64_t), sizeof(std::uint64_t)) + (layout->buffers ? slots * sizeof(std::uint32_t) : 0);
        const NSUInteger rounded = (set->bytes + ResourceAlignment - 1) / ResourceAlignment * ResourceAlignment;
        const auto reuse = pool.released.lower_bound(rounded);
        if (reuse != pool.released.end()) {
            set->offset = reuse->second;
            set->bytes = reuse->first;
            pool.released.erase(reuse);
        } else {
            if (pool.used + rounded > pool.capacity) {
                for (std::uint32_t j = 0; j < i; ++j) {
                    pool.sets.erase(As<DescriptorSet>(sets[j]));
                    delete As<DescriptorSet>(sets[j]);
                    sets[j] = VK_NULL_HANDLE;
                }
                return VK_ERROR_OUT_OF_POOL_MEMORY;
            }
            set->offset = pool.used;
            set->bytes = rounded;
            pool.used += rounded;
        }
        set->count = static_cast<std::uint32_t>(slots);
        set->slots = reinterpret_cast<std::uint64_t*>(pool.contents + set->offset);
        std::memset(set->slots, 0, set->bytes);
        layout->WriteImmutable(set->slots);
        if (layout->buffers) {
            set->sizes = reinterpret_cast<std::uint32_t*>(set->slots + slots);
            set->slots[layout->sizesSlot] = pool.storage.gpuAddress + set->offset + slots * sizeof(std::uint64_t);
        }
        pool.sets.insert(set.get());
        sets[i] = To<VkDescriptorSet>(set.release());
    }
    return VK_SUCCESS;
}

VkResult VKAPI_CALL FreeDescriptorSets(VkDevice, VkDescriptorPool pool, std::uint32_t count, const VkDescriptorSet* sets) {
    auto& owner = *As<DescriptorPool>(pool);
    for (std::uint32_t i = 0; i < count; ++i) {
        auto* set = As<DescriptorSet>(sets[i]);
        if (set == nullptr) continue;
        owner.released.emplace(set->bytes, set->offset);
        owner.sets.erase(set);
        delete set;
    }
    return VK_SUCCESS;
}

}

std::uint64_t BufferDescriptor(const VkDescriptorBufferInfo& info) {
    if (info.buffer == VK_NULL_HANDLE) return 0;
    const auto* buffer = As<Buffer>(info.buffer);
    return buffer->memory == nullptr ? 0 : buffer->memory->address + buffer->offset + info.offset;
}

std::uint32_t BufferRange(const VkDescriptorBufferInfo& info) {
    if (info.buffer == VK_NULL_HANDLE) return 0;
    const auto range = info.range == VK_WHOLE_SIZE ? As<Buffer>(info.buffer)->size - info.offset : info.range;
    return static_cast<std::uint32_t>(std::min<VkDeviceSize>(range, 0xffffffffu));
}

void WriteDescriptors(const SetLayout& layout, std::uint64_t* slots, std::uint32_t* sizes, const VkWriteDescriptorSet& write) {
    std::uint32_t binding = write.dstBinding;
    std::uint32_t element = write.dstArrayElement;
    for (std::uint32_t i = 0; i < write.descriptorCount; ++i, ++element) {
        const auto* target = layout.Find(binding);
        while (target != nullptr && element >= target->count && target != &layout.bindings.back()) {
            element -= target->count;
            target = layout.Find(++binding);
        }
        if (target == nullptr) throw std::runtime_error("Metal backend: a descriptor write names a binding the layout lacks");
        switch (write.descriptorType) {
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
            slots[target->slot + element] = BufferDescriptor(write.pBufferInfo[i]);
            if (sizes != nullptr) sizes[target->slot + element] = BufferRange(write.pBufferInfo[i]);
            break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            slots[target->slot + element] = TextureDescriptor(write.pImageInfo[i].imageView);
            break;
        case VK_DESCRIPTOR_TYPE_SAMPLER:
            if (!target->immutable) slots[target->slot + element] = SamplerDescriptor(write.pImageInfo[i].sampler);
            break;
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
            slots[target->slot + element] = TextureDescriptor(write.pImageInfo[i].imageView);
            if (!target->immutable) slots[target->slot + target->count + element] = SamplerDescriptor(write.pImageInfo[i].sampler);
            break;
        default:
            throw MetalUnsupported("Metal backend: descriptor type " + std::to_string(static_cast<unsigned>(write.descriptorType)) + " writes are not implemented");
        }
    }
}

namespace {

void VKAPI_CALL UpdateDescriptorSets(VkDevice, std::uint32_t writeCount, const VkWriteDescriptorSet* writes, std::uint32_t copyCount, const VkCopyDescriptorSet* copies) {
    for (std::uint32_t i = 0; i < writeCount; ++i) {
        auto* set = As<DescriptorSet>(writes[i].dstSet);
        WriteDescriptors(*set->layout, set->slots, set->sizes, writes[i]);
    }
    for (std::uint32_t i = 0; i < copyCount; ++i) {
        const auto& copy = copies[i];
        const auto* source = As<DescriptorSet>(copy.srcSet);
        auto* destination = As<DescriptorSet>(copy.dstSet);
        const auto* from = source->layout->Find(copy.srcBinding);
        const auto* to = destination->layout->Find(copy.dstBinding);
        if (from == nullptr || to == nullptr || from->type != to->type || from->type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) throw MetalUnsupported("Metal backend: this descriptor copy is not implemented");
        std::memcpy(destination->slots + to->slot + copy.dstArrayElement, source->slots + from->slot + copy.srcArrayElement, copy.descriptorCount * sizeof(std::uint64_t));
        if (destination->sizes != nullptr && source->sizes != nullptr) std::memcpy(destination->sizes + to->slot + copy.dstArrayElement, source->sizes + from->slot + copy.srcArrayElement, copy.descriptorCount * sizeof(std::uint32_t));
    }
}

}

void RegisterPipelineFunctions(const Register& use) {
    use("vkCreateShaderModule", reinterpret_cast<PFN_vkVoidFunction>(&CreateShaderModule));
    use("vkDestroyShaderModule", reinterpret_cast<PFN_vkVoidFunction>(&DestroyShaderModule));
    use("vkCreateDescriptorSetLayout", reinterpret_cast<PFN_vkVoidFunction>(&CreateDescriptorSetLayout));
    use("vkDestroyDescriptorSetLayout", reinterpret_cast<PFN_vkVoidFunction>(&DestroyDescriptorSetLayout));
    use("vkGetDescriptorSetLayoutSupport", reinterpret_cast<PFN_vkVoidFunction>(&GetDescriptorSetLayoutSupport));
    use("vkCreatePipelineLayout", reinterpret_cast<PFN_vkVoidFunction>(&CreatePipelineLayout));
    use("vkDestroyPipelineLayout", reinterpret_cast<PFN_vkVoidFunction>(&DestroyPipelineLayout));
    use("vkCreatePipelineCache", reinterpret_cast<PFN_vkVoidFunction>(&CreatePipelineCache));
    use("vkDestroyPipelineCache", reinterpret_cast<PFN_vkVoidFunction>(&DestroyPipelineCache));
    use("vkGetPipelineCacheData", reinterpret_cast<PFN_vkVoidFunction>(&GetPipelineCacheData));
    use("vkMergePipelineCaches", reinterpret_cast<PFN_vkVoidFunction>(&MergePipelineCaches));
    use("vkCreateComputePipelines", reinterpret_cast<PFN_vkVoidFunction>(&CreateComputePipelines));
    use("vkDestroyPipeline", reinterpret_cast<PFN_vkVoidFunction>(&DestroyPipeline));
    use("vkCreateDescriptorPool", reinterpret_cast<PFN_vkVoidFunction>(&CreateDescriptorPool));
    use("vkDestroyDescriptorPool", reinterpret_cast<PFN_vkVoidFunction>(&DestroyDescriptorPool));
    use("vkResetDescriptorPool", reinterpret_cast<PFN_vkVoidFunction>(&ResetDescriptorPool));
    use("vkAllocateDescriptorSets", reinterpret_cast<PFN_vkVoidFunction>(&AllocateDescriptorSets));
    use("vkFreeDescriptorSets", reinterpret_cast<PFN_vkVoidFunction>(&FreeDescriptorSets));
    use("vkUpdateDescriptorSets", reinterpret_cast<PFN_vkVoidFunction>(&UpdateDescriptorSets));
}

}
