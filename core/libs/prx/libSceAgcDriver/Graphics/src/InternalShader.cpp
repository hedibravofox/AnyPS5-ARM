#include "prx/libSceAgcDriver/Graphics/include/InternalShader.hpp"
#include "MslBackend/MslEmitter.hpp"
#include <cstdlib>
#include <string>

namespace AgcDriver::Graphics {

namespace {

bool UsesSpirv() {
#ifdef __APPLE__
    const char* choice = std::getenv("APS5_INTERNAL_SHADERS");
    return choice != nullptr && std::string_view(choice) == "spirv";
#else
    return true;
#endif
}

}

VkShaderModule CreateInternalShader(const Context& context, std::string_view msl, std::array<std::uint32_t, 3> workgroup, std::span<const std::uint32_t> spirv, const char* operation, bool storesMemory) {
    if (UsesSpirv()) return CreateShaderModule(context, spirv.data(), spirv.size_bytes(), operation);
    ShaderRecompiler::MslProgram program;
    program.source = std::string(msl);
    program.entryPoint = "main0";
    program.workgroup = workgroup;
    program.storesMemory = storesMemory;
    const auto words = ShaderRecompiler::PackMslModuleWords(program);
    return CreateShaderModule(context, words.data(), words.size() * sizeof(std::uint32_t), operation);
}

}
