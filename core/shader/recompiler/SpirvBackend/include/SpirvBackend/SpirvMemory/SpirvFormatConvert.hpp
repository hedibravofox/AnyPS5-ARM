#ifndef CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVMEMORY_SPIRVFORMATCONVERT_HPP
#define CORE_SHADER_RECOMPILIER_SPIRVBACKEND_INCLUDE_SPIRVBACKEND_SPIRVMEMORY_SPIRVFORMATCONVERT_HPP

#include "SpirvBackend/SpirvEmitterState.hpp"
#include "EmitterSupport/BufferFormatInfo.hpp"
#include <cstdint>

namespace ShaderRecompiler {

std::uint32_t EmitTBufferBitcastU32ToI32(SpirvEmitterState& state, std::uint32_t value);
std::uint32_t EmitUFloatToF32Bits(SpirvEmitterState& state, std::uint32_t raw, std::uint32_t bits);
std::uint32_t NormalizeFormatComponent(SpirvEmitterState& state, const BufferFormatInfo& info, std::uint32_t component, std::uint32_t raw);
std::uint32_t NormalizeFormatComponentWidth(SpirvEmitterState& state, FormatComponentType type, std::uint32_t bits, std::uint32_t raw);
void EmitDeviceAtomicMemoryBarrier(SpirvEmitterState& state);
void EmitDeviceAtomicMemoryBarrier(SpirvEmitterState& state, std::uint32_t memorySemantics);
std::uint32_t EmitDsSwizzleTargetLane(SpirvEmitterState& state, std::uint32_t subid, std::uint32_t control);

}

#endif
