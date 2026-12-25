#ifndef CORE_SHADER_RECOMPILER_DEVICEFEATURE_HPP
#define CORE_SHADER_RECOMPILER_DEVICEFEATURE_HPP

#include <cstdint>

namespace ShaderRecompiler::DeviceFeature {

inline constexpr std::uint32_t Shader = 1u;
inline constexpr std::uint32_t Geometry = 2u;
inline constexpr std::uint32_t Tessellation = 3u;
inline constexpr std::uint32_t Float16 = 9u;
inline constexpr std::uint32_t Float64 = 10u;
inline constexpr std::uint32_t Int64 = 11u;
inline constexpr std::uint32_t Int64Atomics = 12u;
inline constexpr std::uint32_t Int16 = 22u;
inline constexpr std::uint32_t ImageGatherExtended = 25u;
inline constexpr std::uint32_t StorageImageMultisample = 27u;
inline constexpr std::uint32_t SampledImageArrayDynamicIndexing = 29u;
inline constexpr std::uint32_t StorageImageArrayDynamicIndexing = 31u;
inline constexpr std::uint32_t ClipDistance = 32u;
inline constexpr std::uint32_t CullDistance = 33u;
inline constexpr std::uint32_t MinLod = 42u;
inline constexpr std::uint32_t Sampled1D = 43u;
inline constexpr std::uint32_t Image1D = 44u;
inline constexpr std::uint32_t ImageMSArray = 48u;
inline constexpr std::uint32_t ImageQuery = 50u;
inline constexpr std::uint32_t InterpolationFunction = 52u;
inline constexpr std::uint32_t StorageImageReadWithoutFormat = 55u;
inline constexpr std::uint32_t StorageImageWriteWithoutFormat = 56u;
inline constexpr std::uint32_t MultiViewport = 57u;
inline constexpr std::uint32_t GroupNonUniform = 61u;
inline constexpr std::uint32_t GroupNonUniformVote = 62u;
inline constexpr std::uint32_t GroupNonUniformArithmetic = 63u;
inline constexpr std::uint32_t GroupNonUniformBallot = 64u;
inline constexpr std::uint32_t GroupNonUniformShuffle = 65u;
inline constexpr std::uint32_t GroupNonUniformShuffleRelative = 66u;
inline constexpr std::uint32_t GroupNonUniformClustered = 67u;
inline constexpr std::uint32_t GroupNonUniformQuad = 68u;
inline constexpr std::uint32_t DrawParameters = 4427u;
inline constexpr std::uint32_t StorageBuffer8BitAccess = 4448u;
inline constexpr std::uint32_t DenormPreserve = 4464u;
inline constexpr std::uint32_t DenormFlushToZero = 4465u;
inline constexpr std::uint32_t SignedZeroInfNanPreserve = 4466u;
inline constexpr std::uint32_t RoundingModeRTE = 4467u;
inline constexpr std::uint32_t StencilExport = 5013u;
inline constexpr std::uint32_t Int64Image = 5016u;
inline constexpr std::uint32_t ShaderClock = 5055u;
inline constexpr std::uint32_t ShaderViewportIndexLayer = 5254u;
inline constexpr std::uint32_t MeshShading = 5283u;
inline constexpr std::uint32_t FragmentBarycentric = 5284u;
inline constexpr std::uint32_t ShaderNonUniform = 5301u;
inline constexpr std::uint32_t RuntimeDescriptorArray = 5302u;
inline constexpr std::uint32_t SampledImageArrayNonUniformIndexing = 5307u;
inline constexpr std::uint32_t StorageImageArrayNonUniformIndexing = 5309u;
inline constexpr std::uint32_t PhysicalStorageBufferAddresses = 5347u;
inline constexpr std::uint32_t FragmentShaderPixelInterlock = 5378u;
inline constexpr std::uint32_t DemoteToHelperInvocation = 5379u;
inline constexpr std::uint32_t FMA = 6030u;

}

#endif
