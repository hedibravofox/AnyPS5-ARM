#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "MslBackend/MslEmitter.hpp"
#include "prx/libSceAgcDriver/Execution/include/MetalImages.hpp"
#include <string>

namespace AgcDriver::Graphics {

VkShaderModule CreateInternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, const char* operation, bool storesMemory) {
    ShaderRecompiler::MslProgram program;
    program.source = std::string(msl);
    program.entryPoint = "main0";
    program.workgroup = workgroup;
    program.storesMemory = storesMemory;
    const auto words = ShaderRecompiler::PackMslModuleWords(program);
    return CreateShaderModule(context, words.data(), words.size() * sizeof(std::uint32_t), operation);
}

InternalShader::InternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, const std::string& operation, bool storesMemory) : device(context.device), module(CreateInternalShader(context, msl, workgroup, operation.c_str(), storesMemory)) {}

InternalShader::~InternalShader() {
    reinterpret_cast<PFN_vkDestroyShaderModule>(Metal::NativeDeviceFunction("vkDestroyShaderModule"))(device, module, nullptr);
}

}
