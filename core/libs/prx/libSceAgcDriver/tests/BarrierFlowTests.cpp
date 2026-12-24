#include "EmitterSupport/BarrierFlow.hpp"
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <initializer_list>
#include <string>

using namespace ShaderRecompiler;

namespace {

struct Builder {
    IrProgram program;
    std::size_t block = 0;

    explicit Builder(std::size_t blocks) {
        for (std::size_t index = 0; index < blocks; ++index) {
            auto& created = program.CreateBlock();
            program.BlockOrder().push_back(&created);
            BlockInfo info{};
            info.id = static_cast<std::uint32_t>(index);
            info.startPc = static_cast<std::uint32_t>(index * 0x10u);
            program.Metadata().blockInfo.push_back(info);
        }
        program.SetEntryBlock(*program.BlockOrder().front());
    }

    IrValue& Constant(std::uint32_t value) {
        auto& created = program.CreateValue(IrOpcode::Void, IrType::U32);
        created.SetImmediateU32(value);
        return created;
    }

    IrValue& Emit(IrOpcode opcode, IrType type, std::initializer_list<IrValue*> arguments) {
        auto& created = program.CreateValue(opcode, type);
        for (auto* argument : arguments) created.AddArgument(argument);
        program.BlockOrder()[block]->AppendInstruction(&created);
        return created;
    }

    IrValue& Lane() { return Emit(IrOpcode::LaneId, IrType::U32, {}); }
    IrValue& User() { return Emit(IrOpcode::GetUserData, IrType::U32, {&Constant(0u)}); }
    IrValue& Below(IrValue& value) { return Emit(IrOpcode::ULessThan32, IrType::U1, {&value, &Constant(3u)}); }

    IrValue& Join(std::initializer_list<std::pair<std::size_t, IrValue*>> operands) {
        auto& phi = Emit(IrOpcode::Phi, IrType::U32, {});
        for (const auto& [from, value] : operands) phi.AddPhiOperand(program.BlockOrder()[from], value);
        return phi;
    }

    void Go(std::size_t from, std::size_t to) {
        auto& term = program.Metadata().blockInfo[from].terminator;
        term.kind = TerminatorKind::Branch;
        term.trueBlock = static_cast<std::uint32_t>(to);
    }

    void If(std::size_t from, IrValue& condition, std::size_t yes, std::size_t no, BranchCondition kind = BranchCondition::SccNonZero) {
        auto& info = program.Metadata().blockInfo[from];
        info.condition = &condition;
        info.terminator.kind = TerminatorKind::ConditionalBranch;
        info.terminator.condition = kind;
        info.terminator.trueBlock = static_cast<std::uint32_t>(yes);
        info.terminator.falseBlock = static_cast<std::uint32_t>(no);
    }

    std::string Reason(std::size_t at, BarrierScope scope) const {
        return BarrierFlow(program, scope).Divergent(*program.BlockOrder()[at]).value_or(std::string());
    }
};

bool failed = false;

void Expect(const char* name, const Builder& builder, std::size_t at, bool subgroup, bool workgroup, const char* part = "") {
    for (const auto scope : {BarrierScope::Subgroup, BarrierScope::Workgroup}) {
        const bool refused = scope == BarrierScope::Subgroup ? subgroup : workgroup;
        const auto reason = builder.Reason(at, scope);
        if (reason.empty() != refused && (reason.empty() || reason.find(part) != std::string::npos)) continue;
        std::fprintf(stderr, "%s, %s barrier: expected %s \"%s\", got \"%s\"\n", name, scope == BarrierScope::Subgroup ? "simdgroup" : "threadgroup", refused ? "a refusal naming" : "none", part, reason.c_str());
        failed = true;
    }
}

Builder Selection(const std::function<IrValue&(Builder&)>& condition, BranchCondition kind = BranchCondition::SccNonZero) {
    Builder b(3);
    b.If(0, condition(b), 1, 2, kind);
    b.Go(1, 2);
    return b;
}

Builder Loop(const std::function<IrValue&(Builder&)>& leaves) {
    Builder b(4);
    auto& condition = leaves(b);
    b.Go(0, 1);
    b.If(1, condition, 3, 2);
    b.Go(2, 1);
    return b;
}

IrValue& LaneTest(Builder& b) { return b.Below(b.Lane()); }
IrValue& UserTest(Builder& b) { return b.Below(b.User()); }

void Selections() {
    const auto lane = Selection(LaneTest);
    Expect("a barrier under a lane comparison", lane, 1, true, true, "depends on LaneId");
    Expect("a barrier after a lane comparison", lane, 2, false, false);
    Expect("a barrier before a lane comparison", lane, 0, false, false);
    Expect("a barrier under a user data comparison", Selection(UserTest), 1, false, false);
}

void SubgroupValues() {
    const char* once = "equal within one subgroup only";
    Expect("a barrier under a first-lane read", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ReadFirstLane, IrType::U32, {&b.Lane(), &b.Below(b.Lane())})); }), 1, false, true, once);
    Expect("a barrier under a ballot", Selection([](Builder& b) -> IrValue& { return b.Emit(IrOpcode::INotEqual64, IrType::U1, {&b.Emit(IrOpcode::Ballot, IrType::U64, {&b.Below(b.Lane())}), &b.Constant(0u)}); }), 1, false, true, once);
    Expect("a barrier under a read of a fixed lane", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ReadLane, IrType::U32, {&b.Lane(), &b.Constant(5u)})); }), 1, false, true, once);
    Expect("a barrier under a read of a lane that differs", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ReadLane, IrType::U32, {&b.Lane(), &b.Lane()})); }), 1, true, true);
    for (const auto kind : {BranchCondition::ExecZero, BranchCondition::ExecNonZero, BranchCondition::VccZero, BranchCondition::VccNonZero}) Expect("a barrier under a vote", Selection(LaneTest, kind), 1, false, true, once);
}

void Loops() {
    Expect("a barrier in a loop a lane comparison leaves", Loop(LaneTest), 2, true, true);
    Expect("a barrier in the header of a loop a lane comparison leaves", Loop(LaneTest), 1, true, true);
    Expect("a barrier after a loop a lane comparison leaves", Loop(LaneTest), 3, false, false);
    Expect("a barrier in a loop user data leaves", Loop(UserTest), 2, false, false);
    Expect("a barrier in a loop a first-lane read leaves", Loop([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ReadFirstLane, IrType::U32, {&b.Lane(), &b.Below(b.Lane())})); }), 2, false, true);
    Builder count(6);
    auto& leaves = LaneTest(count);
    count.Go(0, 1);
    count.block = 1;
    auto& rounds = count.User();
    count.If(1, leaves, 3, 2);
    count.Go(2, 1);
    count.block = 3;
    count.If(3, count.Below(rounds), 4, 5);
    count.Go(4, 5);
    Expect("a barrier under a value of a loop left at different rounds", count, 4, true, true, "in divergent flow");
}

void Exits() {
    Builder early(4);
    early.If(0, LaneTest(early), 1, 2);
    early.program.Metadata().blockInfo[1].terminator.kind = TerminatorKind::Return;
    early.Go(2, 3);
    Expect("a barrier after some lanes return", early, 3, true, true);
    Builder forever(4);
    forever.If(0, LaneTest(forever), 1, 2);
    forever.Go(1, 1);
    forever.Go(2, 3);
    Expect("a barrier some lanes never reach from an endless loop", forever, 3, true, true);
}

void Joins() {
    const auto joined = [](const std::function<IrValue&(Builder&)>& first) {
        Builder b(5);
        b.If(0, first(b), 1, 2);
        b.Go(1, 2);
        b.block = 2;
        b.If(2, b.Below(b.Join({{0, &b.Constant(1u)}, {1, &b.Constant(5u)}})), 3, 4);
        b.Go(3, 4);
        return b;
    };
    Expect("a barrier under a value joined after a lane comparison", joined(LaneTest), 3, true, true, "a Phi where divergent flow meets");
    Expect("a barrier under a value joined after a user data comparison", joined(UserTest), 3, false, false);
    Expect("a barrier under a value joined after a first-lane read", joined([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ReadFirstLane, IrType::U32, {&b.Lane(), &b.Below(b.Lane())})); }), 3, false, true);
    Builder nested(4);
    nested.If(0, LaneTest(nested), 1, 3);
    nested.block = 1;
    nested.If(1, nested.Below(nested.Emit(IrOpcode::ReadFirstLane, IrType::U32, {&nested.Lane(), &nested.Below(nested.Lane())})), 2, 3);
    nested.Go(2, 3);
    Expect("a barrier under a first-lane read of only some lanes", nested, 2, true, true);
}

void Memory() {
    const auto read = [](IrOpcode writer) {
        return Selection([writer](Builder& b) -> IrValue& {
            if (writer != IrOpcode::Void) static_cast<void>(b.Emit(writer, IrType::Void, {}));
            return b.Below(b.Emit(IrOpcode::ReadConstBuffer, IrType::U32, {&b.Constant(0u), &b.Constant(0u)}));
        });
    };
    Expect("a barrier under a scalar buffer word", read(IrOpcode::Void), 1, false, false);
    Expect("a barrier under a scalar buffer word of a program that writes an image", read(IrOpcode::ImageWrite), 1, false, false);
    Expect("a barrier under a scalar buffer word of a program that writes memory", read(IrOpcode::StoreBufferU32), 1, true, true, "of memory StoreBufferU32 may write");
    Expect("a barrier under a scalar buffer word of a program that writes through an address", read(IrOpcode::StoreAddressU32), 1, true, true, "of memory StoreAddressU32 may write");
    const auto racing = read(IrOpcode::StoreBufferU32);
    const auto voted = [&](BarrierScope scope) { return BarrierFlow(racing.program, scope, ScalarBranches::Voted); };
    const auto& blocks = racing.program.BlockOrder();
    if (voted(BarrierScope::Subgroup).Divergent(*blocks[1]) || !voted(BarrierScope::Subgroup).ConditionDiffers(*blocks[0]) || !voted(BarrierScope::Workgroup).Divergent(*blocks[1])) {
        std::fprintf(stderr, "a vote does not settle a branch on a racing read for one subgroup only\n");
        failed = true;
    }
    Expect("a barrier under an atomic result", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::SharedAtomicIAdd32, IrType::U32, {&b.Constant(0u)})); }), 1, true, true, "SharedAtomicIAdd32");
    Expect("a barrier under an LDS word", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::LoadSharedU32, IrType::U32, {&b.Constant(0u)})); }), 1, true, true, "LoadSharedU32");
    Expect("a barrier under a clock", Selection([](Builder& b) -> IrValue& { return b.Below(b.Emit(IrOpcode::ShaderClock, IrType::U32, {})); }), 1, true, true, "ShaderClock");
}

}

int main() {
    try {
        Selections();
        SubgroupValues();
        Loops();
        Exits();
        Joins();
        Memory();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    if (!failed) std::puts("barrier flow tests passed");
    return failed ? 1 : 0;
}
