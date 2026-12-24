#include "EmitterSupport/LaneReductions.hpp"
#include "EmitterSupport/ProgramRequirements.hpp"
#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"

#include <algorithm>
#include <bit>
#include <map>
#include <ranges>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ShaderRecompiler::LaneReductions {

namespace {

const IrValue* StoredWindowValue(const IrValue* load) {
    const auto* slot = load->Argument(0)->Resolve();
    const auto* block = load->Parent();
    if (slot == nullptr || !slot->HasImmediate() || block == nullptr) return nullptr;
    const auto& instructions = block->Instructions();
    auto at = std::find(instructions.begin(), instructions.end(), load);
    if (at == instructions.end()) return nullptr;
    while (at != instructions.begin()) {
        const auto* previous = *--at;
        if (previous->HasImmediate() || previous->Opcode() != IrOpcode::StoreVectorWindow) continue;
        const auto* stored = previous->Argument(0)->Resolve();
        if (stored == nullptr || !stored->HasImmediate()) return nullptr;
        if (stored->ImmediateU32() == slot->ImmediateU32()) return previous->Argument(1)->Resolve();
    }
    return nullptr;
}

}

const IrValue* Resolved(const IrValue* value) {
    value = value != nullptr ? value->Resolve() : nullptr;
    while (value != nullptr && !value->HasImmediate() && value->Opcode() == IrOpcode::LoadVectorWindow) {
        const auto* stored = StoredWindowValue(value);
        if (stored == nullptr) break;
        value = stored;
    }
    return value;
}

namespace {

bool Is(const IrValue* value, IrOpcode opcode) {
    return value != nullptr && !value->HasImmediate() && value->Opcode() == opcode;
}

}

bool IsU32(const IrValue* value, std::uint32_t expected) {
    const auto* resolved = Resolved(value);
    return resolved != nullptr && resolved->HasImmediate() && resolved->Type() == IrType::U32 && resolved->ImmediateU32() == expected;
}

namespace {

template<typename TMatch>
bool EitherOrder(const IrValue* value, TMatch&& match) {
    return match(Resolved(value->Argument(0)), Resolved(value->Argument(1))) || match(Resolved(value->Argument(1)), Resolved(value->Argument(0)));
}

template<typename TMatch>
bool EitherOrder(const std::array<const IrValue*, 2>& operands, TMatch&& match) {
    return match(operands[0], operands[1]) || match(operands[1], operands[0]);
}

std::optional<std::array<const IrValue*, 2>> LaneBitWords(const IrValue* bit) {
    const IrValue* masked = nullptr;
    const IrValue* shifted = nullptr;
    if (!Is(bit, IrOpcode::INotEqual32) || !EitherOrder(bit, [&](const IrValue* value, const IrValue* zero) { masked = value; return IsU32(zero, 0u) && Is(value, IrOpcode::BitwiseAnd32); })) return std::nullopt;
    if (!EitherOrder(masked, [&](const IrValue* value, const IrValue* one) { shifted = value; return IsU32(one, 1u) && Is(value, IrOpcode::ShiftRightLogical32); })) return std::nullopt;
    const auto* index = Resolved(shifted->Argument(1));
    if (!Is(index, IrOpcode::BitwiseAnd32) || !EitherOrder(index, [](const IrValue* lane, const IrValue* mask) { return Is(lane, IrOpcode::LaneId) && IsU32(mask, 31u); })) return std::nullopt;
    const auto* word = Resolved(shifted->Argument(0));
    if (!Is(word, IrOpcode::SelectU32)) return std::array<const IrValue*, 2>{word, word};
    const auto* low = Resolved(word->Argument(0));
    if (!Is(low, IrOpcode::ULessThan32) || !Is(Resolved(low->Argument(0)), IrOpcode::LaneId) || !IsU32(low->Argument(1), 32u)) return std::nullopt;
    return std::array<const IrValue*, 2>{Resolved(word->Argument(1)), Resolved(word->Argument(2))};
}

bool AllOnesWord(const IrValue* word) {
    if (IsU32(word, 0xffffffffu)) return true;
    return Is(word, IrOpcode::BitwiseOr32) && EitherOrder(word, [](const IrValue* inverted, const IrValue* other) {
        return AllOnesWord(inverted) || (Is(inverted, IrOpcode::BitwiseNot32) && Resolved(inverted->Argument(0)) == other);
    });
}

bool AllLanesBit(const IrValue* bit) {
    bit = Resolved(bit);
    if (Is(bit, IrOpcode::LogicalOr) && EitherOrder(bit, [](const IrValue* inverted, const IrValue* other) { return Is(inverted, IrOpcode::LogicalNot) && Resolved(inverted->Argument(0)) == other; })) return true;
    const auto words = LaneBitWords(bit);
    return words && AllOnesWord((*words)[0]) && AllOnesWord((*words)[1]);
}

bool HelperTest(const IrValue* predicate) {
    return Is(predicate, IrOpcode::IEqual32) && EitherOrder(predicate, [](const IrValue* builtin, const IrValue* zero) { return IsU32(zero, 0u) && Is(builtin, IrOpcode::GetBuiltin) && IsU32(builtin->Argument(0), static_cast<std::uint32_t>(StageInputKind::HelperInvocation)) && IsU32(builtin->Argument(1), 0u); });
}

bool HelperOrFalseConjunct(const IrValue* bit) {
    bit = Resolved(bit);
    if (bit == nullptr) return false;
    if (bit->HasImmediate()) return bit->Type() == IrType::Bool && !bit->ImmediateBool();
    if (Is(bit, IrOpcode::LogicalAnd)) return HelperOrFalseConjunct(bit->Argument(0)) || HelperOrFalseConjunct(bit->Argument(1));
    return HelperTest(bit);
}

bool EveryInvocationEnters(IrShaderStage stage) {
    return stage == IrShaderStage::Vertex || stage == IrShaderStage::Local || stage == IrShaderStage::TessellationControl || stage == IrShaderStage::TessellationEvaluation;
}

class EntryLaneWalk {
public:
    explicit EntryLaneWalk(IrShaderStage stage) : everyInvocationEnters(EveryInvocationEnters(stage)) {}

    bool ZeroBit(const IrValue* bit) {
        return Prove(bit, Proof::ZeroBit, [this](const IrValue* value) {
            if (value->HasImmediate()) return value->Type() == IrType::Bool && !value->ImmediateBool();
            if (Is(value, IrOpcode::LogicalAnd)) return HelperOrFalseConjunct(value) || ZeroBit(value->Argument(0)) || ZeroBit(value->Argument(1));
            if (Is(value, IrOpcode::SelectU1)) return ZeroBit(value->Argument(1)) && ZeroBit(value->Argument(2));
            if (Is(value, IrOpcode::Phi)) return Incoming(value, [this](const IrValue* incoming) { return ZeroBit(incoming); });
            if (Is(value, IrOpcode::IEqual32)) return HelperTest(value);
            const auto words = LaneBitWords(value);
            return words && Word((*words)[0], 0u) && Word((*words)[1], 1u);
        });
    }

    bool LaunchedBit(const IrValue* bit) {
        return Prove(bit, Proof::LaunchedBit, [this](const IrValue* value) {
            if (ZeroBit(value)) return true;
            if (value->HasImmediate()) return false;
            if (Is(value, IrOpcode::LogicalAnd)) return LaunchedBit(value->Argument(0)) || LaunchedBit(value->Argument(1));
            if (Is(value, IrOpcode::SelectU1)) return LaunchedBit(value->Argument(1)) && LaunchedBit(value->Argument(2));
            if (Is(value, IrOpcode::Phi)) return Incoming(value, [this](const IrValue* incoming) { return LaunchedBit(incoming); });
            const auto words = LaneBitWords(value);
            return words && LaunchedWord((*words)[0], 0u) && LaunchedWord((*words)[1], 1u);
        });
    }

private:
    enum class Proof : std::uint8_t { ZeroBit, NotHelper, LowWord, HighWord, LowWord64, HighWord64, LaunchedBit, LaunchedLow, LaunchedHigh, LaunchedLow64, LaunchedHigh64 };
    using Key = std::pair<const IrValue*, Proof>;
    struct Assumption {
        std::size_t depth;
        std::uint64_t order;
    };
    static constexpr std::size_t Unbounded = static_cast<std::size_t>(-1);

    bool Spend() {
        if (budget == 0u) return false;
        --budget;
        return true;
    }

    template<typename TCheck>
    bool Prove(const IrValue* value, Proof proof, TCheck&& check) {
        value = Resolved(value);
        if (value == nullptr) return false;
        const Key key{value, proof};
        if (const auto found = settled.find(key); found != settled.end()) return found->second;
        if (const auto found = active.find(key); found != active.end()) return Assume(found->second);
        if (const auto found = assumed.find(key); found != assumed.end()) return Assume(found->second.depth);
        if (!Spend()) return false;
        const auto outer = dependency;
        const auto depth = active.size();
        const auto mark = created;
        dependency = Unbounded;
        active.emplace(key, depth);
        const bool result = check(value);
        active.erase(key);
        const auto inner = dependency;
        const bool holds = result && inner >= depth;
        for (auto entry = assumed.begin(); entry != assumed.end();) {
            if (entry->second.order < mark) {
                ++entry;
                continue;
            }
            if (result && !holds) {
                entry->second.depth = std::min(entry->second.depth, inner);
                ++entry;
                continue;
            }
            if (holds) settled.emplace(entry->first, true);
            entry = assumed.erase(entry);
        }
        if (result && !holds) assumed.emplace(key, Assumption{inner, created++});
        else settled.emplace(key, result);
        dependency = result && !holds ? std::min(outer, inner) : outer;
        return result;
    }

    bool Assume(std::size_t depth) {
        dependency = std::min(dependency, depth);
        return true;
    }

    bool NotHelper(const IrValue* predicate) {
        return Prove(predicate, Proof::NotHelper, [this](const IrValue* value) {
            if (value->HasImmediate()) return everyInvocationEnters && value->Type() == IrType::Bool && value->ImmediateBool();
            switch (value->Opcode()) {
                case IrOpcode::LogicalAnd: return NotHelper(value->Argument(0)) || NotHelper(value->Argument(1));
                case IrOpcode::IEqual32: return HelperTest(value);
                default: return ZeroBit(value);
            }
        });
    }

    bool Word(const IrValue* word, std::uint32_t half) {
        return Prove(word, half == 0u ? Proof::LowWord : Proof::HighWord, [this, half](const IrValue* value) {
            if (value->HasImmediate()) return IsU32(value, 0u);
            switch (value->Opcode()) {
                case IrOpcode::CompositeExtractU32x4: {
                    const auto* ballot = Resolved(value->Argument(0));
                    return IsU32(value->Argument(1), half) && Is(ballot, IrOpcode::Ballot) && NotHelper(ballot->Argument(0));
                }
                case IrOpcode::CompositeExtractU64: return IsU32(value->Argument(1), half) && Word64(value->Argument(0), half);
                case IrOpcode::BitwiseAnd32: return Word(value->Argument(0), half) || Word(value->Argument(1), half);
                case IrOpcode::BitwiseOr32: return Word(value->Argument(0), half) && Word(value->Argument(1), half);
                case IrOpcode::Phi: return Incoming(value, [this, half](const IrValue* incoming) { return Word(incoming, half); });
                default: return false;
            }
        });
    }

    bool Word64(const IrValue* mask, std::uint32_t half) {
        return Prove(mask, half == 0u ? Proof::LowWord64 : Proof::HighWord64, [this, half](const IrValue* value) {
            if (value->HasImmediate()) return value->Type() == IrType::U64 && static_cast<std::uint32_t>(value->ImmediateU64() >> (32u * half)) == 0u;
            switch (value->Opcode()) {
                case IrOpcode::CompositeConstructU64: return Word(value->Argument(half), half);
                case IrOpcode::Phi: return Incoming(value, [this, half](const IrValue* incoming) { return Word64(incoming, half); });
                default: return false;
            }
        });
    }

    bool LaunchedWord(const IrValue* word, std::uint32_t half) {
        return Prove(word, half == 0u ? Proof::LaunchedLow : Proof::LaunchedHigh, [this, half](const IrValue* value) {
            if (Word(value, half)) return true;
            if (value->HasImmediate()) return false;
            switch (value->Opcode()) {
                case IrOpcode::CompositeExtractU32x4: {
                    const auto* ballot = Resolved(value->Argument(0));
                    return IsU32(value->Argument(1), half) && Is(ballot, IrOpcode::Ballot) && LaunchedBit(ballot->Argument(0));
                }
                case IrOpcode::CompositeExtractU64: return IsU32(value->Argument(1), half) && LaunchedWord64(value->Argument(0), half);
                case IrOpcode::BitwiseAnd32: return LaunchedWord(value->Argument(0), half) || LaunchedWord(value->Argument(1), half);
                case IrOpcode::BitwiseOr32: return LaunchedWord(value->Argument(0), half) && LaunchedWord(value->Argument(1), half);
                case IrOpcode::Phi: return Incoming(value, [this, half](const IrValue* incoming) { return LaunchedWord(incoming, half); });
                default: return false;
            }
        });
    }

    bool LaunchedWord64(const IrValue* mask, std::uint32_t half) {
        return Prove(mask, half == 0u ? Proof::LaunchedLow64 : Proof::LaunchedHigh64, [this, half](const IrValue* value) {
            if (Word64(value, half)) return true;
            if (value->HasImmediate()) return false;
            switch (value->Opcode()) {
                case IrOpcode::CompositeConstructU64: return LaunchedWord(value->Argument(half), half);
                case IrOpcode::WqmU64: return LaunchedWord64(value->Argument(0), half);
                case IrOpcode::BitwiseAnd64: return LaunchedWord64(value->Argument(0), half) || LaunchedWord64(value->Argument(1), half);
                case IrOpcode::Phi: return Incoming(value, [this, half](const IrValue* incoming) { return LaunchedWord64(incoming, half); });
                default: return false;
            }
        });
    }

    template<typename TCheck>
    static bool Incoming(const IrValue* phi, TCheck&& check) {
        bool result = phi->ArgumentCount() != 0u;
        for (std::size_t index = 0; result && index < phi->ArgumentCount(); ++index) result = check(phi->Argument(index));
        return result;
    }

    bool everyInvocationEnters;
    std::map<Key, std::size_t> active;
    std::map<Key, Assumption> assumed;
    std::map<Key, bool> settled;
    std::size_t dependency = Unbounded;
    std::uint64_t created = 0u;
    std::uint32_t budget = 2048u;
};

bool EveryLaneBit(const IrValue* bit, bool constantTrue) {
    const auto* resolved = Resolved(bit);
    if (constantTrue && resolved != nullptr && resolved->HasImmediate()) return resolved->Type() == IrType::Bool && resolved->ImmediateBool();
    return AllLanesBit(resolved);
}

bool WritesEveryLane(const IrValue& update) {
    const auto flags = update.Flags<DppMoveFlags>();
    return flags.boundControl && flags.rowMask == 0xfu && flags.bankMask == 0xfu && EveryLaneBit(update.Argument(2), true);
}

bool KeepsNoOldValue(const IrValue& permlane) {
    const auto flags = permlane.Flags<PermlaneFlags>();
    return flags.fetchInactive || flags.boundControl || EveryLaneBit(permlane.Argument(3), true);
}

bool UpperLaneTest(const IrValue* bit) {
    const auto* compare = Resolved(bit);
    return Is(compare, IrOpcode::UGreaterThanEqual32) && Is(Resolved(compare->Argument(0)), IrOpcode::LaneId) && IsU32(compare->Argument(1), 32u);
}

class UpperLaneWalk {
public:
    explicit UpperLaneWalk(IrShaderStage stage) : enters(EveryInvocationEnters(stage)), laneIndexed(enters && stage != IrShaderStage::TessellationControl) {}

    bool ZeroValue(const IrValue* value) {
        value = Resolved(value);
        if (!enters || value == nullptr || !spend()) return false;
        if (value->HasImmediate()) return IsU32(value, 0u);
        if (zeroValues.contains(value)) return true;
        bool zero = false;
        switch (value->Opcode()) {
            case IrOpcode::SelectU32: zero = ZeroValue(value->Argument(2)) && (zeroBit(value->Argument(0)) || ZeroValue(value->Argument(1))); break;
            case IrOpcode::BitwiseOr32: zero = ZeroValue(value->Argument(0)) && ZeroValue(value->Argument(1)); break;
            case IrOpcode::DppMoveU32: zero = ZeroValue(value->Argument(0)); break;
            case IrOpcode::DppUpdateU32: zero = ZeroValue(value->Argument(0)) && (WritesEveryLane(*value) || ZeroValue(value->Argument(1))); break;
            case IrOpcode::Permlane16U32: zero = ZeroValue(value->Argument(0)) && (KeepsNoOldValue(*value) || ZeroValue(value->Argument(4))); break;
            case IrOpcode::Phi: zero = incoming(value, [this](const IrValue* source) { return ZeroValue(source); }); break;
            default: break;
        }
        if (zero && phis.empty()) zeroValues.insert(value);
        return zero;
    }

private:
    bool spend() {
        if (budget == 0u) return false;
        --budget;
        return true;
    }

    bool zeroBit(const IrValue* bit) {
        bit = Resolved(bit);
        if (bit == nullptr || !spend()) return false;
        if (bit->HasImmediate()) return bit->Type() == IrType::Bool && !bit->ImmediateBool();
        switch (bit->Opcode()) {
            case IrOpcode::LogicalAnd: return zeroBit(bit->Argument(0)) || zeroBit(bit->Argument(1));
            case IrOpcode::SelectU1: return zeroBit(bit->Argument(2)) && (zeroBit(bit->Argument(0)) || zeroBit(bit->Argument(1)));
            case IrOpcode::Phi: return incoming(bit, [this](const IrValue* source) { return zeroBit(source); });
            case IrOpcode::INotEqual32: return EitherOrder(bit, [this](const IrValue* value, const IrValue* zero) { return IsU32(zero, 0u) && ZeroValue(value); });
            case IrOpcode::ULessThan32: return belowUpperLanes(bit->Argument(0), bit->Argument(1));
            case IrOpcode::UGreaterThan32: return belowUpperLanes(bit->Argument(1), bit->Argument(0));
            default: return false;
        }
    }

    bool belowUpperLanes(const IrValue* index, const IrValue* bound) {
        const auto* limit = Resolved(bound);
        return limit != nullptr && limit->HasImmediate() && limit->Type() == IrType::U32 && limit->ImmediateU32() <= 32u && upperLaneIndex(index);
    }

    bool upperLaneIndex(const IrValue* index) {
        index = Resolved(index);
        if (!laneIndexed || index == nullptr || !spend()) return false;
        if (Is(index, IrOpcode::LaneId)) return true;
        if (Is(index, IrOpcode::BitCount32)) {
            const auto* mask = Resolved(index->Argument(0));
            return Is(mask, IrOpcode::SelectU32) && IsU32(mask->Argument(1), 0xffffffffu) && UpperLaneTest(mask->Argument(0));
        }
        return Is(index, IrOpcode::IAdd32) && EitherOrder(index, [this](const IrValue* counted, const IrValue* added) { return Is(added, IrOpcode::BitCount32) && upperLaneIndex(counted); });
    }

    template<typename TCheck>
    bool incoming(const IrValue* phi, TCheck&& check) {
        if (!phis.insert(phi).second) return true;
        bool result = phi->ArgumentCount() != 0u;
        for (std::size_t index = 0; result && index < phi->ArgumentCount(); ++index) result = check(phi->Argument(index));
        phis.erase(phi);
        return result;
    }

    bool enters;
    bool laneIndexed;
    std::unordered_set<const IrValue*> zeroValues;
    std::unordered_set<const IrValue*> phis;
    std::uint32_t budget = 1024u;
};

class OwnLaneSelectorWalk {
public:
    explicit OwnLaneSelectorWalk(const IrProgram& program) : program(program) {}

    bool Selector(const IrValue* value, const IrBlock* reader) {
        value = Resolved(value);
        if (Is(value, IrOpcode::FindILsb32)) return ownMask(value->Argument(0), reader);
        if (!Is(value, IrOpcode::SelectU32)) return false;
        const auto* first = Resolved(value->Argument(1));
        const auto* test = Resolved(value->Argument(0));
        if (!Is(first, IrOpcode::FindILsb32) || !Is(test, IrOpcode::INotEqual32)) return false;
        const auto* mask = Resolved(first->Argument(0));
        return EitherOrder(test, [mask](const IrValue* word, const IrValue* zero) { return word == mask && IsU32(zero, 0u); }) && ownMask(mask, reader);
    }

    bool Address(const IrValue* value) {
        value = Resolved(value);
        return Is(value, IrOpcode::ShiftLeftLogical32) && IsU32(value->Argument(1), 2u) && walk(value->Argument(0), LaneKind);
    }

private:
    static constexpr std::uint32_t LowKind = 0u;
    static constexpr std::uint32_t HighKind = 1u;
    static constexpr std::uint32_t OwnBitKind = 2u;
    static constexpr std::uint32_t NonEmptyKind = 3u;
    static constexpr std::uint32_t LaneKind = 4u;

    bool ownMask(const IrValue* mask, const IrBlock* reader) {
        return walk(mask, LowKind) && nonEmpty(mask, reader, nullptr);
    }

    bool walk(const IrValue* value, std::uint32_t kind) {
        value = Resolved(value);
        if (value == nullptr || !spend()) return false;
        const std::pair<const IrValue*, std::uint32_t> key{value, kind};
        if (const auto found = known.find(key); found != known.end()) return found->second;
        bool result = false;
        if (Is(value, IrOpcode::Phi)) {
            if (!assumed.insert(key).second) return true;
            result = value->ArgumentCount() != 0u;
            for (std::size_t index = 0; result && index < value->ArgumentCount(); ++index) {
                result = kind == NonEmptyKind ? nonEmpty(value->Argument(index), value->PhiBlock(index), value->Parent()) : walk(value->Argument(index), kind);
            }
            assumed.erase(key);
        } else if (kind == OwnBitKind) {
            result = holdsOwnBit(value);
        } else if (kind == LaneKind) {
            result = lane(value);
        } else if (kind != NonEmptyKind) {
            result = ownWord(value, kind);
        }
        if (!result || assumed.empty()) known.emplace(key, result);
        return result;
    }

    bool nonEmpty(const IrValue* word, const IrBlock* block, const IrBlock* entered) {
        word = Resolved(word);
        if (word == nullptr) return false;
        if (walk(word, OwnBitKind)) return true;
        for (const IrBlock* at = block; at != nullptr && spend(); entered = at, at = at->Predecessors().front()) {
            if (entered != nullptr && tested(at, entered, word)) return true;
            if (at == word->Parent() || at->Predecessors().size() != 1u) break;
        }
        return walk(word, NonEmptyKind);
    }

    bool tested(const IrBlock* from, const IrBlock* to, const IrValue* word) {
        const auto& blocks = program.BlockOrder();
        const auto& infos = program.Metadata().blockInfo;
        if (blocks.size() != infos.size()) return false;
        const auto at = std::ranges::find(blocks, from);
        if (at == blocks.end()) return false;
        const auto& info = infos[static_cast<std::size_t>(at - blocks.begin())];
        if (info.terminator.kind != TerminatorKind::ConditionalBranch || info.condition == nullptr) return false;
        const auto target = [&](std::uint32_t id) -> const IrBlock* {
            const auto found = std::ranges::find(infos, id, &BlockInfo::id);
            return found == infos.end() ? nullptr : blocks[static_cast<std::size_t>(found - infos.begin())];
        };
        const auto* taken = target(info.terminator.trueBlock);
        const auto* skipped = target(info.terminator.falseBlock);
        if (taken == skipped || (to != taken && to != skipped)) return false;
        return implies(info.condition, to == taken, word);
    }

    bool implies(const IrValue* condition, bool holds, const IrValue* word) {
        condition = Resolved(condition);
        if (condition == nullptr || !spend()) return false;
        if (Is(condition, IrOpcode::LogicalNot)) return implies(condition->Argument(0), !holds, word);
        if (Is(condition, holds ? IrOpcode::LogicalAnd : IrOpcode::LogicalOr)) return implies(condition->Argument(0), holds, word) || implies(condition->Argument(1), holds, word);
        const bool nonZero = holds ? Is(condition, IrOpcode::INotEqual32) || Is(condition, IrOpcode::INotEqual64) : Is(condition, IrOpcode::IEqual32) || Is(condition, IrOpcode::IEqual64);
        return nonZero && EitherOrder(condition, [&](const IrValue* value, const IrValue* zero) { return ZeroImmediate(zero) && holdsWord(value, word); });
    }

    bool holdsWord(const IrValue* value, const IrValue* word) {
        if (value == word) return true;
        if (Is(value, IrOpcode::CompositeConstructU64)) return Resolved(value->Argument(0)) == word && walk(value->Argument(1), HighKind);
        return Is(value, IrOpcode::BitwiseOr32) && EitherOrder(value, [&](const IrValue* low, const IrValue* high) { return low == word && walk(high, HighKind); });
    }

    static bool ZeroImmediate(const IrValue* value) {
        return value != nullptr && value->HasImmediate() && ((value->Type() == IrType::U32 && value->ImmediateU32() == 0u) || (value->Type() == IrType::U64 && value->ImmediateU64() == 0u));
    }

    bool holdsOwnBit(const IrValue* word) {
        if (word->HasImmediate()) return word->Type() == IrType::U32 && (word->ImmediateU32() & 1u) != 0u;
        switch (word->Opcode()) {
            case IrOpcode::CompositeExtractU32x4: {
                const auto* ballot = Resolved(word->Argument(0));
                const auto* active = Is(ballot, IrOpcode::Ballot) ? Resolved(ballot->Argument(0)) : nullptr;
                return active != nullptr && active->HasImmediate() && active->Type() == IrType::Bool && active->ImmediateBool() && IsU32(word->Argument(1), 0u);
            }
            case IrOpcode::BitwiseAnd32: return walk(word->Argument(0), OwnBitKind) && walk(word->Argument(1), OwnBitKind);
            case IrOpcode::BitwiseOr32: return walk(word->Argument(0), OwnBitKind) || walk(word->Argument(1), OwnBitKind);
            case IrOpcode::SelectU32: return walk(word->Argument(1), OwnBitKind) && walk(word->Argument(2), OwnBitKind);
            default: return false;
        }
    }

    bool lane(const IrValue* value) {
        if (Is(value, IrOpcode::LaneId)) return true;
        if (Is(value, IrOpcode::BitwiseAnd32)) return walk(value->Argument(0), LaneKind) || walk(value->Argument(1), LaneKind);
        return Is(value, IrOpcode::SelectU32) && firstActive(value);
    }

    bool firstActive(const IrValue* select) {
        const auto* test = Resolved(select->Argument(0));
        const IrValue* mask = nullptr;
        if (!Is(test, IrOpcode::INotEqual32) || !EitherOrder(test, [&](const IrValue* word, const IrValue* zero) { mask = word; return IsU32(zero, 0u); }) || !walk(mask, LowKind) || !walk(select->Argument(2), LaneKind)) return false;
        const auto first = [mask](const IrValue* value) { return Is(value, IrOpcode::FindILsb32) && Resolved(value->Argument(0)) == mask; };
        const auto* taken = Resolved(select->Argument(1));
        return first(taken) || (Is(taken, IrOpcode::IAdd32) && EitherOrder(taken, [&](const IrValue* base, const IrValue* found) { return first(found) && walk(base, LaneKind); }));
    }

    bool ownWord(const IrValue* word, std::uint32_t half) {
        if (word->HasImmediate()) return word->Type() == IrType::U32 && (word->ImmediateU32() & (half == LowKind ? ~1u : ~0u)) == 0u;
        switch (word->Opcode()) {
            case IrOpcode::CompositeExtractU32x4: {
                const auto* index = Resolved(word->Argument(1));
                return Is(Resolved(word->Argument(0)), IrOpcode::Ballot) && index != nullptr && index->HasImmediate() && (half == LowKind || index->ImmediateU32() != 0u);
            }
            case IrOpcode::BitwiseAnd32: return walk(word->Argument(0), half) || walk(word->Argument(1), half);
            case IrOpcode::BitwiseOr32:
            case IrOpcode::BitwiseXor32: return walk(word->Argument(0), half) && walk(word->Argument(1), half);
            case IrOpcode::SelectU32: return walk(word->Argument(1), half) && walk(word->Argument(2), half);
            case IrOpcode::ShiftRightLogical32: return walk(word->Argument(0), half);
            default: return false;
        }
    }

    bool spend() {
        if (budget == 0u) return false;
        --budget;
        return true;
    }

    const IrProgram& program;
    std::map<std::pair<const IrValue*, std::uint32_t>, bool> known;
    std::set<std::pair<const IrValue*, std::uint32_t>> assumed;
    std::uint32_t budget = 4096u;
};

}

std::optional<std::uint32_t> DppFirstLaneSource(std::uint32_t control) {
    if ((control & DppMoveFlags::Lanes8) != 0u) return control & 7u;
    if (control <= 0xffu) return control & 3u;
    if (control >= 0x101u && control <= 0x10fu) return control & 0xfu;
    if (control >= 0x121u && control <= 0x12fu) return 16u - (control & 0xfu);
    if (control == 0x140u) return 15u;
    if (control == 0x141u) return 7u;
    if (control >= 0x150u && control <= 0x16fu) return control & 0xfu;
    return std::nullopt;
}

std::uint32_t DsSwizzleFirstLaneSource(std::uint32_t control) {
    if ((control & 0xe000u) == 0xe000u) return 0u;
    if ((control & 0xc000u) == 0xc000u) {
        const std::uint32_t rotate = (control >> 5u) & 0x1fu;
        return ((control & 0x400u) != 0u ? 32u - rotate : rotate) & ~control & 0x1fu;
    }
    if ((control & 0x8000u) != 0u) return control & 3u;
    return ((control >> 5u) ^ (control >> 10u)) & 0x1fu;
}

namespace {

bool RowShiftFlags(const IrValue* value, std::uint32_t control, bool zeroFill) {
    const auto flags = value->Flags<DppMoveFlags>();
    return flags.control == control && flags.rowMask == 0xfu && flags.bankMask == 0xfu && (!flags.boundControl || zeroFill) && !flags.fetchInactive;
}

const IrValue* Unflushed(const IrValue* value) {
    if (!Is(value, IrOpcode::SelectU32)) return value;
    const auto* kept = Resolved(value->Argument(2));
    const auto masked = [kept](const IrValue* candidate, std::uint32_t mask) {
        return Is(candidate, IrOpcode::BitwiseAnd32) && EitherOrder(candidate, [&](const IrValue* source, const IrValue* constant) { return source == kept && IsU32(constant, mask); });
    };
    const auto* condition = Resolved(value->Argument(0));
    const bool exponentZero = Is(condition, IrOpcode::IEqual32) && EitherOrder(condition, [&](const IrValue* exponent, const IrValue* zero) { return IsU32(zero, 0u) && masked(exponent, 0x7f800000u); });
    return exponentZero && masked(Resolved(value->Argument(1)), 0x80000000u) ? kept : value;
}

std::optional<std::array<const IrValue*, 2>> ReductionOperands(const IrValue* combined, const WaveReduction& reduction) {
    if (reduction.floating) {
        combined = Unflushed(combined);
        if (!Is(combined, IrOpcode::BitCastU32F32)) return std::nullopt;
        combined = Resolved(combined->Argument(0));
    }
    if (!Is(combined, reduction.opcode)) return std::nullopt;
    std::array<const IrValue*, 2> operands{Resolved(combined->Argument(0)), Resolved(combined->Argument(1))};
    if (!reduction.floating) return operands;
    for (auto& operand : operands) {
        if (!Is(operand, IrOpcode::BitCastF32U32)) return std::nullopt;
        operand = Unflushed(Resolved(operand->Argument(0)));
    }
    return operands;
}

const IrValue* RowScanStepInput(const IrValue* step, const WaveReduction& reduction, std::uint32_t control, bool narrow) {
    const bool zeroFill = narrow && reduction.identity == 0u && !reduction.floating;
    if (!Is(step, IrOpcode::DppUpdateU32) || !RowShiftFlags(step, control, zeroFill) || !EveryLaneBit(step->Argument(2), narrow)) return nullptr;
    const auto* previous = zeroFill && WritesEveryLane(*step) ? nullptr : Resolved(step->Argument(1));
    const IrValue* input = nullptr;
    const auto operands = ReductionOperands(Resolved(step->Argument(0)), reduction);
    const bool matched = operands && EitherOrder(*operands, [&](const IrValue* moved, const IrValue* own) {
        input = own;
        return (previous == nullptr || own == previous) && Is(moved, IrOpcode::DppMoveU32) && RowShiftFlags(moved, control, zeroFill) && Resolved(moved->Argument(0)) == own && EveryLaneBit(moved->Argument(1), narrow);
    });
    return matched ? input : nullptr;
}

const IrValue* Unmasked(const IrValue* value, bool narrow) {
    while (Is(value, IrOpcode::SelectU32) && EveryLaneBit(value->Argument(0), narrow)) value = Resolved(value->Argument(1));
    return value;
}

bool CrossesRowsOf(const IrValue* value, const IrValue* scan, bool narrow) {
    const auto* permlane = Unmasked(value, narrow);
    if (!Is(permlane, IrOpcode::Permlane16U32)) return false;
    const auto flags = permlane->Flags<PermlaneFlags>();
    return flags.x16 && !flags.fetchInactive && Resolved(permlane->Argument(0)) == scan && IsU32(permlane->Argument(1), 0xffffffffu) && IsU32(permlane->Argument(2), 0xffffffffu) && EveryLaneBit(permlane->Argument(3), narrow);
}

}

std::optional<HalfWaveScan> MatchHalfWaveScan(const IrValue* value, IrShaderStage stage, bool narrow, bool anyKeys, bool launchedKeys) {
    const auto* combined = Unmasked(Resolved(value), narrow);
    std::optional<std::array<const IrValue*, 2>> operands;
    const auto reduction = std::find_if(WaveReductions.begin(), WaveReductions.end(), [&](const WaveReduction& candidate) { return (operands = ReductionOperands(combined, candidate)).has_value(); });
    const IrValue* scan = nullptr;
    if (reduction == WaveReductions.end() || !EitherOrder(*operands, [&](const IrValue* own, const IrValue* crossed) { scan = own; return CrossesRowsOf(crossed, own, narrow); })) return std::nullopt;
    for (const auto control : {0x118u, 0x114u, 0x112u, 0x111u}) {
        scan = RowScanStepInput(scan, *reduction, control, narrow);
        if (scan == nullptr) return std::nullopt;
    }
    const auto* source = Unmasked(scan, narrow);
    const bool entryKeys = Is(source, IrOpcode::SelectU32) && IsU32(source->Argument(2), reduction->identity) && EntryLaneWalk{stage}.ZeroBit(source->Argument(0));
    const bool upperKeys = narrow && reduction->identity == 0u && !reduction->floating && UpperLaneWalk{stage}.ZeroValue(source);
    const bool selectedKeys = anyKeys && Is(source, IrOpcode::SelectU32) && IsU32(source->Argument(2), reduction->identity);
    const bool helperKeys = !entryKeys && !upperKeys && !selectedKeys && launchedKeys && Is(source, IrOpcode::SelectU32) && IsU32(source->Argument(2), reduction->identity) && EntryLaneWalk{stage}.LaunchedBit(source->Argument(0));
    if (!entryKeys && !upperKeys && !selectedKeys && !helperKeys) return std::nullopt;
    return HalfWaveScan{&*reduction, source, helperKeys};
}

namespace {

std::optional<std::array<const IrValue*, 2>> ExecWords(const IrValue* bit, std::uint32_t depth = 0u) {
    bit = Resolved(bit);
    if (const auto words = LaneBitWords(bit)) return words;
    if (bit == nullptr || depth > 8u || !bit->IsPhi() || bit->Type() != IrType::Bool || bit->Parent() == nullptr) return std::nullopt;
    std::vector<std::array<const IrValue*, 2>> incoming;
    for (std::size_t index = 0; index < bit->ArgumentCount(); ++index) {
        const auto words = ExecWords(bit->Argument(index), depth + 1u);
        if (!words) return std::nullopt;
        incoming.push_back(*words);
    }
    std::array<const IrValue*, 2> result{};
    for (std::size_t half = 0; half < 2u; ++half) {
        for (const auto* candidate : bit->Parent()->Instructions()) {
            if (!candidate->IsPhi() || candidate->Type() != IrType::U32 || candidate->ArgumentCount() != bit->ArgumentCount()) continue;
            const bool matches = std::ranges::all_of(std::views::iota(std::size_t{0}, bit->ArgumentCount()), [&](std::size_t index) {
                for (std::size_t other = 0; other < candidate->ArgumentCount(); ++other) {
                    if (candidate->PhiBlock(other) == bit->PhiBlock(index)) return Resolved(candidate->Argument(other)) == incoming[index][half];
                }
                return false;
            });
            if (matches) {
                result[half] = candidate;
                break;
            }
        }
        if (result[half] == nullptr) return std::nullopt;
    }
    return result;
}

std::optional<std::uint32_t> ActiveBallotWord(const IrValue* word) {
    if (!Is(word, IrOpcode::CompositeExtractU32x4)) return std::nullopt;
    const auto* ballot = Resolved(word->Argument(0));
    const auto* active = Is(ballot, IrOpcode::Ballot) ? Resolved(ballot->Argument(0)) : nullptr;
    const auto* index = Resolved(word->Argument(1));
    if (active == nullptr || !active->HasImmediate() || active->Type() != IrType::Bool || !active->ImmediateBool() || index == nullptr || !index->HasImmediate()) return std::nullopt;
    return index->ImmediateU32();
}

bool WordImplies(const IrValue* stronger, const IrValue* weaker, std::uint32_t depth = 0u) {
    stronger = Resolved(stronger);
    weaker = Resolved(weaker);
    if (stronger == nullptr || weaker == nullptr || depth > 8u) return false;
    if (stronger == weaker) return true;
    const auto ballot = ActiveBallotWord(weaker);
    if (ballot && ActiveBallotWord(stronger) == ballot) return true;
    if (Is(weaker, IrOpcode::BitwiseAnd32) && WordImplies(stronger, weaker->Argument(0), depth + 1u) && WordImplies(stronger, weaker->Argument(1), depth + 1u)) return true;
    return Is(stronger, IrOpcode::BitwiseAnd32) && (WordImplies(stronger->Argument(0), weaker, depth + 1u) || WordImplies(stronger->Argument(1), weaker, depth + 1u));
}

bool LaneBitImplies(const IrValue* stronger, const IrValue* weaker) {
    stronger = Resolved(stronger);
    weaker = Resolved(weaker);
    if (stronger == weaker) return true;
    const auto strong = ExecWords(stronger);
    const auto weak = ExecWords(weaker);
    return strong && weak && WordImplies((*strong)[0], (*weak)[0]) && WordImplies((*strong)[1], (*weak)[1]);
}

bool NonNegativeKeys(const IrValue* key, const IrValue* active, const IrProgram& program) {
    std::unordered_map<const IrBlock*, std::size_t> position;
    for (std::size_t index = 0; index < program.BlockOrder().size(); ++index) position.emplace(program.BlockOrder()[index], index);
    const auto backEdge = [&](const IrValue* phi, std::size_t index) {
        const auto from = position.find(phi->PhiBlock(index));
        const auto to = position.find(phi->Parent());
        return from == position.end() || to == position.end() || from->second >= to->second;
    };
    using Node = std::pair<const IrValue*, bool>;
    const auto hash = [](const Node& node) { return std::hash<const IrValue*>{}(node.first) ^ static_cast<std::size_t>(node.second); };
    std::vector<Node> nodes;
    std::unordered_map<Node, bool, decltype(hash)> holds(0, hash);
    std::unordered_set<Node, decltype(hash)> implied(0, hash);
    std::vector<Node> pending{{Resolved(key), false}};
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        const auto* value = node.first;
        if (value == nullptr || holds.contains(node)) continue;
        if (nodes.size() >= 4096u) return false;
        holds.emplace(node, true);
        nodes.push_back(node);
        if (value->HasImmediate()) continue;
        const auto push = [&](std::size_t index, bool carried) { pending.push_back({Resolved(value->Argument(index)), carried}); };
        switch (value->Opcode()) {
            case IrOpcode::BitCastU32F32:
            case IrOpcode::BitCastF32U32: push(0, node.second); break;
            case IrOpcode::FPMax32:
            case IrOpcode::BitwiseAnd32: push(0, node.second); push(1, node.second); break;
            case IrOpcode::SelectU32:
            case IrOpcode::SelectF32:
                push(1, node.second);
                if (!node.second && LaneBitImplies(active, value->Argument(0))) implied.insert(node);
                else push(2, node.second);
                break;
            case IrOpcode::Phi:
                for (std::size_t index = 0; index < value->ArgumentCount(); ++index) push(index, node.second || backEdge(value, index));
                break;
            default: break;
        }
    }
    const auto immediate = [](const IrValue* value) {
        if (value->Type() == IrType::U32) return (value->ImmediateU32() & 0x80000000u) == 0u && value->ImmediateU32() <= 0x7f800000u;
        if (value->Type() == IrType::F32) return std::bit_cast<std::uint32_t>(value->ImmediateF32()) <= 0x7f800000u;
        return false;
    };
    const auto evaluate = [&](const Node& node) {
        const auto* value = node.first;
        const auto at = [&](std::size_t index, bool carried) { const auto found = holds.find({Resolved(value->Argument(index)), carried}); return found != holds.end() && found->second; };
        if (value->HasImmediate()) return immediate(value);
        switch (value->Opcode()) {
            case IrOpcode::BitCastU32F32:
            case IrOpcode::BitCastF32U32: return at(0, node.second);
            case IrOpcode::FPSaturate32: return true;
            case IrOpcode::FPMax32: return at(0, node.second) || at(1, node.second);
            case IrOpcode::BitwiseAnd32: return (IsU32(value->Argument(1), 0x80000000u) && at(0, node.second)) || (IsU32(value->Argument(0), 0x80000000u) && at(1, node.second));
            case IrOpcode::SelectU32:
            case IrOpcode::SelectF32: return at(1, node.second) && (implied.contains(node) || at(2, node.second));
            case IrOpcode::Phi: return std::ranges::all_of(std::views::iota(std::size_t{0}, value->ArgumentCount()), [&](std::size_t index) { return at(index, node.second || backEdge(value, index)); });
            default: return false;
        }
    };
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto& node : nodes) {
            auto& current = holds[node];
            if (current && !evaluate(node)) {
                current = false;
                changed = true;
            }
        }
    }
    return holds[Node{Resolved(key), false}];
}

template<typename TSink>
bool ReachesOnlyThroughBitOps(const IrValue* value, TSink&& sink) {
    std::vector<const IrValue*> pending{value};
    std::unordered_set<const IrValue*> seen;
    while (!pending.empty()) {
        const auto* current = pending.back();
        pending.pop_back();
        for (const auto* user : current->Uses()) {
            if (!seen.insert(user).second || sink(user)) continue;
            if (!Is(user, IrOpcode::BitwiseAnd32) && !Is(user, IrOpcode::IEqual32) && !Is(user, IrOpcode::SelectU32) && !Is(user, IrOpcode::BitCastF32U32)) return false;
            pending.push_back(user);
        }
    }
    return true;
}

const IrValue* ElectedAtomicMax(const IrValue* read, const HalfWaveScan& scan, const IrProgram& program) {
    if (scan.reduction->opcode != IrOpcode::FPMax32 || read == nullptr) return nullptr;
    const auto* active = Resolved(scan.source->Argument(0));
    const auto* key = Resolved(scan.source->Argument(1));
    std::array<const IrValue*, 2> lanes{};
    for (const auto* user : read->Uses()) {
        if (!Is(user, IrOpcode::ReadLane) || Resolved(user->Argument(0)) != read) return nullptr;
        const auto* selector = Resolved(user->Argument(1));
        if (selector == nullptr || !selector->HasImmediate() || ((selector->ImmediateU32() & 63u) != 31u && (selector->ImmediateU32() & 63u) != 63u)) return nullptr;
        auto& slot = lanes[(selector->ImmediateU32() & 63u) == 63u ? 1u : 0u];
        if (slot != nullptr) return nullptr;
        slot = user;
    }
    if (lanes[0] == nullptr || lanes[1] == nullptr) return nullptr;
    const IrValue* combined = nullptr;
    const auto combine = [&](const IrValue* user) {
        if (!Is(user, IrOpcode::FPMax32)) return false;
        if (combined == nullptr) combined = user;
        return user == combined;
    };
    if (!ReachesOnlyThroughBitOps(lanes[0], combine) || !ReachesOnlyThroughBitOps(lanes[1], combine) || combined == nullptr || combined->UseCount() != 1u) return nullptr;
    const auto* bits = *combined->Uses().begin();
    const auto operands = Is(bits, IrOpcode::BitCastU32F32) ? ReductionOperands(bits, *scan.reduction) : std::nullopt;
    if (!operands || !EitherOrder(*operands, [&](const IrValue* low, const IrValue* high) { return low == lanes[0] && high == lanes[1]; })) return nullptr;
    if (bits->UseCount() != 1u) return nullptr;
    const auto* data = *bits->Uses().begin();
    if (!Is(data, IrOpcode::SelectU32) || Resolved(data->Argument(1)) != bits) return nullptr;
    const auto* written = Resolved(data->Argument(0));
    if (!LaneBitImplies(written, active) || !LaneBitImplies(active, written)) return nullptr;
    const IrValue* atomic = nullptr;
    const IrValue* equal = nullptr;
    const auto sink = [&](const IrValue* user) {
        if ((Is(user, IrOpcode::BufferAtomicUMax32) || Is(user, IrOpcode::BufferAtomicSMax32)) && Resolved(user->Argument(4)) == data && atomic == nullptr) {
            atomic = user;
            return true;
        }
        if (Is(user, IrOpcode::FPOrdEqual32) && (equal == nullptr || equal == user)) {
            equal = user;
            return true;
        }
        return false;
    };
    if (!ReachesOnlyThroughBitOps(data, sink) || atomic == nullptr || equal == nullptr || atomic->HasUses()) return nullptr;
    const auto compared = [](const IrValue* operand) {
        operand = Resolved(operand);
        return Is(operand, IrOpcode::BitCastF32U32) ? Unflushed(Resolved(operand->Argument(0))) : nullptr;
    };
    if (!EitherOrder(equal, [&](const IrValue* own, const IrValue* other) { return compared(own) == data && compared(other) == key; }) || equal->UseCount() != 1u) return nullptr;
    const auto* elected = *equal->Uses().begin();
    if (!Is(elected, IrOpcode::LogicalAnd) || !EitherOrder(elected, [&](const IrValue* lane, const IrValue* test) { return lane == written && test == equal; })) return nullptr;
    if (Resolved(atomic->Argument(5)) != elected) return nullptr;
    for (const auto* user : elected->Uses()) {
        if (user == atomic) continue;
        if (Is(user, IrOpcode::LogicalNot) && std::ranges::all_of(user->Uses(), [](const IrValue* branch) { return Is(branch, IrOpcode::Reference); })) continue;
        if (Is(user, IrOpcode::SelectU32) && Resolved(user->Argument(0)) == elected && std::ranges::all_of(user->Uses(), [&](const IrValue* consumer) { return consumer == atomic; })) continue;
        return nullptr;
    }
    if (!NonNegativeKeys(key, active, program)) return nullptr;
    const auto uniform = WaveUniformValues(program);
    const auto steady = [&](std::size_t index) {
        const auto* operand = Resolved(atomic->Argument(index));
        if (Is(operand, IrOpcode::SelectU32) && Resolved(operand->Argument(0)) == elected) operand = Resolved(operand->Argument(1));
        return operand != nullptr && (operand->HasImmediate() || uniform.contains(operand));
    };
    return steady(0u) && steady(1u) && steady(2u) && steady(3u) ? atomic : nullptr;
}

}

std::optional<HalfWaveScan> MatchElectedMaxScan(const IrValue* read, const IrProgram& program) {
    read = Resolved(read);
    const auto scan = MatchHalfWaveScan(read, program.Resources().stage, false, true);
    if (!scan || ElectedAtomicMax(read, *scan, program) == nullptr) return std::nullopt;
    return scan;
}

bool CrossesElectedMaxScan(const IrValue& permlane, const IrProgram& program) {
    std::vector<const IrValue*> pending{&permlane};
    std::unordered_set<const IrValue*> seen;
    std::vector<const IrValue*> reads;
    std::vector<const IrValue*> masked;
    while (!pending.empty()) {
        const auto* current = pending.back();
        pending.pop_back();
        for (const auto* user : current->Uses()) {
            if (!seen.insert(user).second) continue;
            if (Is(user, IrOpcode::ReadLane)) {
                reads.push_back(Resolved(user->Argument(0)));
                continue;
            }
            if (Is(user, IrOpcode::SelectU32) && Resolved(user->Argument(2)) == current && Resolved(user->Argument(1)) != current && user->UseCount() == 1u) {
                const auto* atomic = *user->Uses().begin();
                if ((Is(atomic, IrOpcode::BufferAtomicUMax32) || Is(atomic, IrOpcode::BufferAtomicSMax32)) && Resolved(atomic->Argument(5)) == Resolved(user->Argument(0)) && Resolved(atomic->Argument(4)) != user) {
                    masked.push_back(atomic);
                    continue;
                }
            }
            if (!Is(user, IrOpcode::BitwiseAnd32) && !Is(user, IrOpcode::IEqual32) && !Is(user, IrOpcode::SelectU32) && !Is(user, IrOpcode::BitCastF32U32) && !Is(user, IrOpcode::BitCastU32F32) && !Is(user, IrOpcode::FPMax32)) return false;
            pending.push_back(user);
        }
    }
    std::vector<const IrValue*> elected;
    const bool crossed = !reads.empty() && std::ranges::all_of(reads, [&](const IrValue* read) {
        const auto* combined = Unmasked(read, false);
        const auto operands = combined != nullptr ? ReductionOperands(combined, *std::ranges::find(WaveReductions, IrOpcode::FPMax32, &WaveReduction::opcode)) : std::nullopt;
        const auto scan = MatchHalfWaveScan(read, program.Resources().stage, false, true);
        const auto* atomic = scan ? ElectedAtomicMax(read, *scan, program) : nullptr;
        if (atomic != nullptr) elected.push_back(atomic);
        return operands && std::ranges::any_of(*operands, [&](const IrValue* operand) { return Unmasked(operand, false) == &permlane; }) && atomic != nullptr;
    });
    return crossed && std::ranges::all_of(masked, [&](const IrValue* atomic) { return std::ranges::find(elected, atomic) != elected.end(); });
}

namespace {

bool ActiveMaskedWord(const IrValue* word, std::uint32_t depth = 0u) {
    word = Resolved(word);
    if (word == nullptr || depth > 8u) return false;
    if (Is(word, IrOpcode::CompositeExtractU32x4)) {
        const auto* ballot = Resolved(word->Argument(0));
        const auto* active = ballot != nullptr && Is(ballot, IrOpcode::Ballot) ? Resolved(ballot->Argument(0)) : nullptr;
        return active != nullptr && active->HasImmediate() && active->Type() == IrType::Bool && active->ImmediateBool() && IsU32(word->Argument(1), 0u);
    }
    return Is(word, IrOpcode::BitwiseAnd32) && (ActiveMaskedWord(word->Argument(0), depth + 1u) || ActiveMaskedWord(word->Argument(1), depth + 1u));
}

bool ActiveMaskedBit(const IrValue* bit) {
    const auto words = LaneBitWords(Resolved(bit));
    return words && ActiveMaskedWord((*words)[0]) && ActiveMaskedWord((*words)[1]);
}

}

std::optional<HalfWaveScan> MatchRowScan(const IrValue* value, IrShaderStage stage, bool narrow) {
    const auto* top = Unmasked(Resolved(value), narrow);
    for (const auto& reduction : WaveReductions) {
        if (reduction.floating) continue;
        const IrValue* scan = top;
        for (const auto control : {0x118u, 0x114u, 0x112u, 0x111u}) {
            scan = RowScanStepInput(scan, reduction, control, narrow);
            if (scan == nullptr) break;
        }
        if (scan == nullptr) continue;
        const auto* source = Unmasked(scan, narrow);
        if (Is(source, IrOpcode::SelectU32) && IsU32(source->Argument(2), reduction.identity) && (ActiveMaskedBit(source->Argument(0)) || EntryLaneWalk{stage}.ZeroBit(source->Argument(0)))) return HalfWaveScan{&reduction, source};
    }
    return std::nullopt;
}

bool UpperLanesReadZero(const IrValue* value, IrShaderStage stage) {
    return UpperLaneWalk{stage}.ZeroValue(value);
}

bool SelectsOwnLane(const IrValue* selector, const IrBlock* block, const IrProgram& program) {
    return OwnLaneSelectorWalk{program}.Selector(selector, block);
}

bool AddressesOwnLane(const IrValue* address, const IrProgram& program) {
    return OwnLaneSelectorWalk{program}.Address(address);
}

}
