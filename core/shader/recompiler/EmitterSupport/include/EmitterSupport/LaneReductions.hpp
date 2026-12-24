#ifndef CORE_SHADER_RECOMPILIER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_LANEREDUCTIONS_HPP
#define CORE_SHADER_RECOMPILIER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_LANEREDUCTIONS_HPP

#include "IntermediateRepresentation/IrProgram.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace ShaderRecompiler::LaneReductions {

struct WaveReduction {
    IrOpcode opcode;
    std::uint32_t identity;
    bool floating = false;
};

inline constexpr std::array<WaveReduction, 9> WaveReductions{{
    {IrOpcode::UMin32, 0xffffffffu},
    {IrOpcode::UMax32, 0u},
    {IrOpcode::SMin32, 0x7fffffffu},
    {IrOpcode::SMax32, 0x80000000u},
    {IrOpcode::IAdd32, 0u},
    {IrOpcode::BitwiseAnd32, 0xffffffffu},
    {IrOpcode::BitwiseOr32, 0u},
    {IrOpcode::FPMin32, 0x7f800000u, true},
    {IrOpcode::FPMax32, 0xff800000u, true},
}};

struct HalfWaveScan {
    const WaveReduction* reduction = nullptr;
    const IrValue* source = nullptr;
    bool helperKeys = false;
};

const IrValue* Resolved(const IrValue* value);
bool IsU32(const IrValue* value, std::uint32_t expected);
std::optional<std::uint32_t> DppFirstLaneSource(std::uint32_t control);
std::uint32_t DsSwizzleFirstLaneSource(std::uint32_t control);
std::optional<HalfWaveScan> MatchHalfWaveScan(const IrValue* value, IrShaderStage stage, bool narrow, bool anyKeys = false, bool launchedKeys = false);
std::optional<HalfWaveScan> MatchElectedMaxScan(const IrValue* read, const IrProgram& program);
bool CrossesElectedMaxScan(const IrValue& permlane, const IrProgram& program);
std::optional<HalfWaveScan> MatchRowScan(const IrValue* value, IrShaderStage stage, bool narrow);
bool UpperLanesReadZero(const IrValue* value, IrShaderStage stage);
bool SelectsOwnLane(const IrValue* selector, const IrBlock* block, const IrProgram& program);
bool AddressesOwnLane(const IrValue* address, const IrProgram& program);

}

#endif
