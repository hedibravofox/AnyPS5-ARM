#ifndef CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_BARRIERFLOW_HPP
#define CORE_SHADER_RECOMPILER_EMITTERSUPPORT_INCLUDE_EMITTERSUPPORT_BARRIERFLOW_HPP

#include "IntermediateRepresentation/IrProgram.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace ShaderRecompiler {

enum class BarrierScope { Subgroup, Workgroup };
enum class ScalarBranches { PerLane, Voted };

class BarrierFlow {
public:
    BarrierFlow(const IrProgram& program, BarrierScope scope, ScalarBranches branches = ScalarBranches::PerLane);
    [[nodiscard]] std::optional<std::string> Divergent(const IrBlock& block) const;
    [[nodiscard]] bool ConditionDiffers(const IrBlock& block) const;

private:
    void BuildFlow();
    [[nodiscard]] std::size_t Meet(std::size_t block) const;
    [[nodiscard]] bool Differs(const IrValue* value) const;
    [[nodiscard]] std::string Root(const IrValue* value) const;
    [[nodiscard]] std::string OwnReason(const IrValue& value) const;
    bool Visit(std::size_t block);
    bool Split(std::size_t block);

    const IrProgram& program;
    BarrierScope scope;
    ScalarBranches branches;
    const IrValue* writer = nullptr;
    std::size_t exit = 0;
    std::vector<std::vector<std::size_t>> successors;
    std::vector<std::size_t> meets;
    std::vector<std::string> decided;
    std::vector<bool> joins;
    std::vector<bool> split;
    std::unordered_map<const IrBlock*, std::size_t> indices;
    std::unordered_map<const IrValue*, std::string> differing;
};

}

#endif
