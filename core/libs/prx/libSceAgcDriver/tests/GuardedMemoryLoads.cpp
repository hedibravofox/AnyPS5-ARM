#include "ControlFlow/GraphBuilder.hpp"
#include "ControlFlow/Structurizer.hpp"
#include "IntermediateRepresentation/IrProgram.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include "Translation/InstructionTranslator.hpp"
#include "Translation/ShaderInputInfoBuilder.hpp"
#include "Optimization/ShaderStageInputInfo.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "Recompiler.hpp"
#include <cstdint>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ShaderRecompiler;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

}

int main() {
    unsigned failures = 0;
    const auto run = [&](std::string_view name, const auto& test) {
        try {
            test();
            std::cout << "guarded memory loads: " << name << " passed\n";
        } catch (const std::exception& error) {
            ++failures;
            std::cout << "guarded memory loads: " << name << ": " << error.what() << '\n';
        }
    };
    run("s_waitcnt_vscnt and buffer_gl0_inv/gl1_inv translate to Waitcnt and ControlNop without the coherent buffer atomics target", [] {
        const auto opcodes = [](std::initializer_list<std::uint32_t> body, bool flag) {
            std::vector<std::uint32_t> code(body);
            code.push_back(0xbf810000u);
            const auto decoded = RdnaInstructionDecoder{}.Decode(code);
            auto cfg = GraphBuilder{}.Build(decoded);
            Structurizer{}.Structurize(cfg);
            GuestContext context{};
            context.waveSize = 32;
            context.compute = ShaderComputeStageInfo{{32u, 1u, 1u}, 0u, {false, false, false}, false, 1u};
            TranslateOptions options{};
            options.stage = ShaderStageKind::Compute;
            options.waveSize = 32;
            options.userDataCount = 0;
            options.inputInfo = BuildShaderStageInputInfo(ShaderStageKind::Compute, context, 32);
            options.coherentBufferAtomics = flag;
            const auto program = InstructionTranslator{}.Translate(decoded, cfg, options);
            std::map<IrOpcode, unsigned> found;
            for (const IrBlock* block : program.BlockOrder()) {
                for (const IrValue* inst : block->Instructions()) ++found[inst->Opcode()];
            }
            return found;
        };
        for (const bool flag : {false, true}) {
            auto base = opcodes({}, flag);
            auto fenced = opcodes({0xbbfd0000u, 0xe1c40000u, 0u, 0xe1c80000u, 0u}, flag);
            const auto added = [&](IrOpcode opcode) { return fenced[opcode] - base[opcode]; };
            if (flag) require(added(IrOpcode::GuestRelease) == 1u && added(IrOpcode::GuestAcquire) == 2u && added(IrOpcode::Waitcnt) == 0u && added(IrOpcode::ControlNop) == 0u, "with the coherent buffer atomics target, s_waitcnt_vscnt is not one GuestRelease or buffer_gl0_inv and buffer_gl1_inv are not two GuestAcquire");
            else require(added(IrOpcode::GuestRelease) == 0u && added(IrOpcode::GuestAcquire) == 0u && added(IrOpcode::Waitcnt) == 1u && added(IrOpcode::ControlNop) == 2u, "without the coherent buffer atomics target, s_waitcnt_vscnt is not one Waitcnt or buffer_gl0_inv and buffer_gl1_inv are not two ControlNop");
        }
        require(!IrOpcodeHasSideEffects(IrOpcode::ControlNop), "ControlNop has side effects, so dead-code elimination keeps buffer_gl0_inv and buffer_gl1_inv");
    });
    run("storage writers keep guarded results", [] {
        IrProgram program;
        program.Resources().stage = IrShaderStage::Pixel;
        require(AnalyzeProgramRequirements(program).readOnlyStorage, "read-only pixel program lost its storage proof");
        program.Resources().stage = IrShaderStage::Compute;
        require(!AnalyzeProgramRequirements(program).readOnlyStorage, "compute entry bookkeeping must keep result guards");
        program.Resources().stage = IrShaderStage::Pixel;
        program.Info().usesFaultBuffer = true;
        require(!AnalyzeProgramRequirements(program).readOnlyStorage, "fault-buffer writes must keep result guards");
        program.Info().usesFaultBuffer = false;
        program.Info().runtimeImageModes.emplace_back().emplace_back().targetMerge = true;
        require(!AnalyzeProgramRequirements(program).readOnlyStorage, "runtime target merge writes must keep result guards");
        program.Info().runtimeImageModes.clear();
        auto& block = program.CreateBlock();
        program.BlockOrder().push_back(&block);
        program.Resources().memoryInfo.emplace_back().kind = ResourceKind::Lds;
        auto& address = program.CreateValue(IrOpcode::Void, IrType::U32);
        address.SetImmediateU32(0u);
        auto& active = program.CreateValue(IrOpcode::Void, IrType::Bool);
        active.SetImmediateBool(true);
        auto& load = program.CreateValue(IrOpcode::LoadSharedU32, IrType::U32);
        load.AddArgument(&address);
        load.AddArgument(&active);
        block.AppendInstruction(&load);
        require(!AnalyzeProgramRequirements(program).readOnlyStorage, "read-only LDS may allocate storage and must keep result guards");
    });
    if (failures != 0) {
        return 1;
    }
    std::cout << "Guarded memory load tests passed\n";
    return 0;
}
