#include "MslSlotUses.hpp"
#include "PipelineSpecialization.hpp"
#include "RuntimeAbi.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view SpecPrefix = "APS5_SPEC_";
constexpr std::array<std::string_view, 4> SlotPrefixes{"APS5_TABLE_0_", "APS5_IMAGE_0_", "APS5_BUFFER_0_", "APS5_BUFFER_BYTES_0_"};

bool IsWord(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
}

bool IsSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

std::optional<std::uint32_t> Number(std::string_view text) {
    if (text.ends_with('u')) text.remove_suffix(1);
    int base = 10;
    if (text.starts_with("0x")) {
        text.remove_prefix(2);
        base = 16;
    }
    std::uint32_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

std::optional<std::uint32_t> Suffix(std::string_view word, std::string_view prefix) {
    if (!word.starts_with(prefix)) return std::nullopt;
    word.remove_prefix(prefix.size());
    if (word.empty() || word.front() < '0' || word.front() > '9' || word.ends_with('u')) return std::nullopt;
    return Number(word);
}

std::optional<std::uint32_t> SlotBinding(std::string_view word) {
    for (const auto prefix : SlotPrefixes) {
        if (const auto binding = Suffix(word, prefix)) return binding;
    }
    return std::nullopt;
}

MslFixedCondition Opposite(MslFixedCondition condition) {
    switch (condition.test) {
    case MslFixedTest::Equal: condition.test = MslFixedTest::NotEqual; break;
    case MslFixedTest::NotEqual: condition.test = MslFixedTest::Equal; break;
    case MslFixedTest::Below: condition.test = MslFixedTest::AtLeast; break;
    case MslFixedTest::AtLeast: condition.test = MslFixedTest::Below; break;
    case MslFixedTest::AnyBit: condition.test = MslFixedTest::NoBit; break;
    case MslFixedTest::NoBit: condition.test = MslFixedTest::AnyBit; break;
    }
    return condition;
}

bool Holds(const MslFixedCondition& condition, std::uint32_t value) {
    switch (condition.test) {
    case MslFixedTest::Equal: return value == condition.value;
    case MslFixedTest::NotEqual: return value != condition.value;
    case MslFixedTest::Below: return value < condition.value;
    case MslFixedTest::AtLeast: return value >= condition.value;
    case MslFixedTest::AnyBit: return (value & condition.value) != 0u;
    case MslFixedTest::NoBit: return (value & condition.value) == 0u;
    }
    throw std::logic_error("MSL slot uses: unknown test");
}

struct Path {
    std::vector<MslFixedCondition> conditions;
    bool uncertain = false;
    bool never = false;

    Path With(const std::vector<MslFixedCondition>& added, bool unsure) const {
        Path path = *this;
        path.conditions.insert(path.conditions.end(), added.begin(), added.end());
        path.uncertain |= unsure;
        return path;
    }
};

struct Condition {
    std::vector<MslFixedCondition> fixed;
    bool runtime = false;
    bool uncertain = false;
    bool never = false;
};

class SlotReader {
public:
    explicit SlotReader(std::string_view source) {
        Split(source);
        Match();
        Block(0, tokens.size(), {});
        uses.uses.assign(found.begin(), found.end());
        uses.complete = true;
    }

    MslSlotUses uses;

private:
    std::vector<std::string_view> tokens;
    std::vector<std::size_t> partner;
    std::set<MslSlotUse> found;
    bool leaves = false;

    void Directive(std::string_view line) {
        line.remove_prefix(1);
        std::vector<std::string_view> words;
        for (std::size_t at = 0; at < line.size();) {
            if (!IsWord(line[at])) {
                ++at;
                continue;
            }
            const auto start = at;
            while (at < line.size() && IsWord(line[at])) ++at;
            words.push_back(line.substr(start, at - start));
        }
        if (words.size() < 2u || words[0] != "define" || SlotBinding(words[1])) return;
        if (const auto id = Suffix(words[1], SpecPrefix)) {
            const auto value = words.size() == 3u ? Number(words[2]) : std::nullopt;
            if (!value) throw std::runtime_error("MSL slot uses: a fixed value is not a number");
            uses.defaults.emplace(*id, *value);
            return;
        }
        const bool merge = words[1].starts_with("APS5_MERGE_SLOT_");
        for (std::size_t index = 2; index < words.size(); ++index) {
            if (const auto binding = merge ? Suffix(words[index], "APS5_SLOT_0_") : SlotBinding(words[index])) Use(*binding, {});
        }
    }

    void Split(std::string_view source) {
        bool lineStart = true;
        for (std::size_t at = 0; at < source.size();) {
            const char c = source[at];
            if (IsSpace(c)) {
                lineStart |= c == '\n';
                ++at;
                continue;
            }
            if (c == '#' && lineStart) {
                const auto end = std::min(source.find('\n', at), source.size());
                Directive(source.substr(at, end - at));
                at = end;
                continue;
            }
            lineStart = false;
            const auto start = at;
            if (IsWord(c)) {
                while (at < source.size() && IsWord(source[at])) ++at;
            } else {
                constexpr std::array<std::string_view, 7> pairs{"==", "!=", "<=", ">=", "&&", "||", "::"};
                at += std::ranges::find(pairs, source.substr(at, 2)) != pairs.end() ? 2u : 1u;
            }
            tokens.push_back(source.substr(start, at - start));
        }
    }

    void Match() {
        partner.assign(tokens.size(), 0u);
        std::vector<std::size_t> open;
        for (std::size_t index = 0; index < tokens.size(); ++index) {
            const auto token = tokens[index];
            if (token == "(" || token == "[" || token == "{") open.push_back(index);
            if (token != ")" && token != "]" && token != "}") continue;
            const auto wanted = token == ")" ? "(" : token == "]" ? "[" : "{";
            if (open.empty() || tokens[open.back()] != wanted) throw std::runtime_error("MSL slot uses: unbalanced brackets");
            partner[open.back()] = index;
            partner[index] = open.back();
            open.pop_back();
        }
        if (!open.empty()) throw std::runtime_error("MSL slot uses: unbalanced brackets");
    }

    std::string_view At(std::size_t index) const { return index < tokens.size() ? tokens[index] : std::string_view(); }

    std::size_t Close(std::size_t open, std::string_view bracket) const {
        if (At(open) != bracket) throw std::runtime_error("MSL slot uses: a statement without its " + std::string(bracket));
        return partner[open];
    }

    bool Opens(std::size_t index) const { return tokens[index] == "(" || tokens[index] == "[" || tokens[index] == "{"; }

    void Use(std::uint32_t binding, const Path& path) {
        if (path.never) return;
        MslSlotUse use{binding, path.uncertain, path.conditions};
        std::ranges::sort(use.conditions);
        const auto repeated = std::ranges::unique(use.conditions);
        use.conditions.erase(repeated.begin(), repeated.end());
        found.insert(std::move(use));
    }

    void Merge(Condition& into, const Condition& part) const {
        into.fixed.insert(into.fixed.end(), part.fixed.begin(), part.fixed.end());
        into.runtime |= part.runtime;
        into.uncertain |= part.uncertain;
        into.never |= part.never;
    }

    std::optional<MslFixedCondition> Comparison(std::size_t begin, std::size_t end) const {
        if (end - begin == 1u) {
            if (const auto id = Suffix(tokens[begin], SpecPrefix)) return MslFixedCondition{*id, MslFixedTest::NotEqual, 0u};
            return std::nullopt;
        }
        if (end - begin == 7u && tokens[begin] == "(" && partner[begin] == begin + 4u && tokens[begin + 2u] == "&") {
            const auto masked = Suffix(tokens[begin + 1u], SpecPrefix);
            const auto mask = Number(tokens[begin + 3u]);
            const auto test = tokens[begin + 5u];
            if (!masked || !mask || Number(tokens[begin + 6u]) != 0u || (test != "!=" && test != "==")) return std::nullopt;
            return MslFixedCondition{*masked, test == "!=" ? MslFixedTest::AnyBit : MslFixedTest::NoBit, *mask};
        }
        if (end - begin != 3u) return std::nullopt;
        auto id = Suffix(tokens[begin], SpecPrefix);
        auto value = Number(tokens[begin + 2u]);
        const bool swapped = !id;
        if (swapped) {
            id = Suffix(tokens[begin + 2u], SpecPrefix);
            value = Number(tokens[begin]);
        }
        if (!id || !value) return std::nullopt;
        const auto test = tokens[begin + 1u];
        if (test == "==") return MslFixedCondition{*id, MslFixedTest::Equal, *value};
        if (test == "!=") return MslFixedCondition{*id, MslFixedTest::NotEqual, *value};
        const bool below = test == (swapped ? ">" : "<");
        const bool above = test == (swapped ? "<" : ">");
        const bool atMost = test == (swapped ? ">=" : "<=");
        const bool atLeast = test == (swapped ? "<=" : ">=");
        if (below) return MslFixedCondition{*id, MslFixedTest::Below, *value};
        if (atLeast) return MslFixedCondition{*id, MslFixedTest::AtLeast, *value};
        if ((!above && !atMost) || *value == 0xffffffffu) return std::nullopt;
        return MslFixedCondition{*id, above ? MslFixedTest::AtLeast : MslFixedTest::Below, *value + 1u};
    }

    Condition Read(std::size_t begin, std::size_t end) const {
        while (end > begin && tokens[begin] == "(" && partner[begin] == end - 1u) {
            ++begin;
            --end;
        }
        std::vector<std::size_t> both;
        std::vector<std::size_t> either;
        for (auto index = begin; index < end; ++index) {
            if (tokens[index] == "&&") both.push_back(index);
            if (tokens[index] == "||") either.push_back(index);
            if (Opens(index)) index = partner[index];
        }
        const auto parts = [&](const std::vector<std::size_t>& breaks) {
            Condition result;
            auto start = begin;
            for (const auto at : breaks) {
                Merge(result, Read(start, at));
                start = at + 1u;
            }
            Merge(result, Read(start, end));
            return result;
        };
        if (!either.empty()) {
            auto result = parts(either);
            result.uncertain |= !result.fixed.empty();
            result.fixed.clear();
            result.never = false;
            result.runtime = true;
            return result;
        }
        if (!both.empty()) return parts(both);
        if (end - begin == 1u && tokens[begin] == "false") return {{}, false, false, true};
        if (const auto comparison = Comparison(begin, end)) return {{*comparison}, false, false, false};
        bool fixed = false;
        bool runtime = false;
        for (auto index = begin; index < end; ++index) {
            const auto token = tokens[index];
            if (Suffix(token, SpecPrefix)) {
                fixed = true;
            } else if (IsWord(token.front()) && (token.front() < '0' || token.front() > '9')) {
                runtime = true;
            }
        }
        return {{}, runtime || !fixed, fixed && !runtime, false};
    }

    Path Taken(const Path& path, const Condition& condition) const {
        auto taken = path.With(condition.fixed, condition.uncertain);
        taken.never |= condition.never;
        return taken;
    }

    Path Skipped(const Path& path, const Condition& condition) const {
        if (condition.never) return path;
        if (condition.uncertain) return path.With({}, true);
        if (condition.runtime || condition.fixed.empty()) return path;
        if (condition.fixed.size() == 1u) return path.With({Opposite(condition.fixed.front())}, false);
        return path.With({}, true);
    }

    void Expression(std::size_t begin, std::size_t end, const Path& path) { Expression(begin, end, path, path); }

    void Expression(std::size_t begin, std::size_t end, const Path& path, const Path& statement) {
        auto start = begin;
        for (auto index = begin; index < end; ++index) {
            const auto token = tokens[index];
            if (const auto binding = SlotBinding(token)) Use(*binding, path);
            if (token == "aps5_push" && At(index + 1u) == "[" && At(index + 2u) != "[") Use(MslPushDataUse, statement);
            if (token == "," || token == "=" || token == ";" || token == "return") start = index + 1u;
            if (Opens(index)) {
                Expression(index + 1u, partner[index], path, statement);
                index = partner[index];
                continue;
            }
            if (token != "?") continue;
            std::size_t depth = 0;
            auto colon = index + 1u;
            for (; colon < end; ++colon) {
                if (tokens[colon] == "?") ++depth;
                if (tokens[colon] == ":" && depth-- == 0u) break;
                if (Opens(colon)) colon = partner[colon];
            }
            if (colon >= end) throw std::runtime_error("MSL slot uses: a choice without its second value");
            auto stop = colon + 1u;
            for (; stop < end && tokens[stop] != "," && tokens[stop] != ";"; ++stop) {
                if (Opens(stop)) stop = partner[stop];
            }
            const auto condition = Read(start, index);
            Expression(index + 1u, colon, Taken(path, condition), statement);
            Expression(colon + 1u, stop, Skipped(path, condition), statement);
            index = stop - 1u;
        }
    }

    void Block(std::size_t begin, std::size_t end, const Path& path) {
        leaves = false;
        while (begin < end) begin = Statement(begin, end, path);
    }

    std::size_t Switch(std::size_t at, const Path& path) {
        const auto close = Close(at + 1u, "(");
        Expression(at + 2u, close, path);
        const auto id = close == at + 3u ? Suffix(tokens[at + 2u], SpecPrefix) : std::nullopt;
        const auto condition = Read(at + 2u, close);
        const auto last = Close(close + 1u, "{");
        std::vector<MslFixedCondition> others;
        for (auto index = close + 2u; index < last; ++index) {
            if (id && tokens[index] == "case") {
                const auto value = Number(At(index + 1u));
                if (!value) throw std::runtime_error("MSL slot uses: a case of a fixed value is not a number");
                others.push_back({*id, MslFixedTest::NotEqual, *value});
            }
            if (Opens(index)) index = partner[index];
        }
        auto current = path.With({}, !id && condition.uncertain);
        bool left = true;
        for (auto index = close + 2u; index < last;) {
            const bool label = tokens[index] == "case";
            if (label || tokens[index] == "default") {
                auto colon = index + 1u;
                while (colon < last && tokens[colon] != ":") ++colon;
                if (id) current = path.With(label ? std::vector<MslFixedCondition>{{*id, MslFixedTest::Equal, *Number(tokens[index + 1u])}} : others, !left);
                left = false;
                index = colon + 1u;
                continue;
            }
            index = Statement(index, last, current);
            left = leaves;
        }
        leaves = false;
        return last + 1u;
    }

    std::size_t Statement(std::size_t at, std::size_t end, const Path& path) {
        const auto token = tokens[at];
        if (token == "{") {
            Block(at + 1u, partner[at], path);
            return partner[at] + 1u;
        }
        if (token == "if") {
            const auto close = Close(at + 1u, "(");
            Expression(at + 2u, close, path);
            const auto condition = Read(at + 2u, close);
            auto next = Statement(close + 1u, end, Taken(path, condition));
            if (next < end && tokens[next] == "else") next = Statement(next + 1u, end, Skipped(path, condition));
            leaves = false;
            return next;
        }
        if (token == "switch") return Switch(at, path);
        if (token == "for" || token == "while") {
            const auto close = Close(at + 1u, "(");
            Expression(at + 2u, close, path);
            const auto next = Statement(close + 1u, end, path);
            leaves = false;
            return next;
        }
        if (token == "do") {
            const auto next = Statement(at + 1u, end, path);
            leaves = false;
            return next;
        }
        auto stop = at;
        for (; stop < end && tokens[stop] != ";"; ++stop) {
            if (tokens[stop] == "{" && stop > at && tokens[stop - 1u] == ")") {
                Expression(at, stop, path);
                Block(stop + 1u, partner[stop], path);
                leaves = false;
                return partner[stop] + 1u;
            }
            if (Opens(stop)) stop = partner[stop];
        }
        Expression(at, stop, path);
        leaves = token == "break" || token == "return" || token == "continue";
        return stop + 1u;
    }
};

}

MslSlotUses CollectMslSlotUses(std::string_view source) {
    return SlotReader(source).uses;
}

MslSlotDifference CompareMslSlots(const MslReachedSlots& reached, std::span<const std::uint32_t> bindings, bool pushData) {
    const std::set<std::uint32_t> expected(bindings.begin(), bindings.end());
    MslSlotDifference difference;
    for (const auto binding : expected) {
        if (!std::ranges::binary_search(reached.bindings, binding)) difference.missing.push_back(binding);
    }
    for (const auto binding : reached.bindings) {
        if (expected.contains(binding)) continue;
        const auto kind = binding % static_cast<std::uint32_t>(RuntimeAbi::Binding::Count);
        const bool shaderData = binding < RuntimeAbi::ImageStorageTableBinding && (kind == static_cast<std::uint32_t>(RuntimeAbi::Binding::FlattenedSrt) || kind == static_cast<std::uint32_t>(RuntimeAbi::Binding::ShaderData));
        (shaderData ? difference.unusedShaderData : difference.extra).push_back(binding);
    }
    difference.uncertain = reached.uncertain;
    difference.pushData = reached.readsPushData != pushData;
    return difference;
}

MslReachedSlots ReachedMslSlots(const MslSlotUses& uses, const std::map<std::uint32_t, std::uint32_t>& values) {
    std::set<std::uint32_t> certain;
    std::set<std::uint32_t> unsure;
    for (const auto& use : uses.uses) {
        bool reached = true;
        bool known = !use.uncertain;
        for (const auto& condition : use.conditions) {
            if (PipelineSpecialization::IsDispatchSupplied(condition.id) || PipelineSpecialization::IsAtomicLockTable(condition.id)) continue;
            auto value = values.find(condition.id);
            if (value == values.end()) {
                value = uses.defaults.find(condition.id);
                if (value == uses.defaults.end()) {
                    known = false;
                    continue;
                }
            }
            reached = reached && Holds(condition, value->second);
        }
        if (reached) (known ? certain : unsure).insert(use.binding);
    }
    MslReachedSlots result;
    for (const auto binding : unsure) {
        if (!certain.contains(binding)) result.uncertain.push_back(binding);
    }
    result.readsPushData = certain.erase(MslPushDataUse) != 0u;
    result.bindings.assign(certain.begin(), certain.end());
    return result;
}

}
