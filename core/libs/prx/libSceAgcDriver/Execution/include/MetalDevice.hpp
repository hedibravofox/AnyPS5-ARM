#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDEVICE_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_EXECUTION_INCLUDE_METALDEVICE_HPP

#include "Recompiler.hpp"
#include "prx/libSceAgcDriver/Execution/include/Pm4.hpp"
#include "prx/libSceAgcDriver/Graphics/include/Shaders.hpp"
#include "prx/libSceAgcDriver/Graphics/include/State.hpp"
#include <cstdint>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>

namespace AgcDriver::Metal {

class MetalUnavailable final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class MetalUnsupported final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

struct MslShader {
    std::string source;
    std::string entryPoint;
    bool bindsResources = false;
};

MslShader TranslateShader(std::span<const std::uint32_t> spirv, ShaderRecompiler::ShaderStage stage);

class MetalDevice {
public:
    MetalDevice();
    ~MetalDevice();
    MetalDevice(const MetalDevice&) = delete;
    MetalDevice& operator=(const MetalDevice&) = delete;
    std::string DeviceName() const;
    void Draw(const Graphics::State& state, const Pm4::DrawParameters& draw, std::span<const Graphics::CompiledShader> shaders);
    void WaitIdle();
    std::uint64_t LibrariesBuilt() const;
    std::uint64_t PipelinesBuilt() const;

private:
    struct Objects;
    std::unique_ptr<Objects> objects;
};

}

#endif
