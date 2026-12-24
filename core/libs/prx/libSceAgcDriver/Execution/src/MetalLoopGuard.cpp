#include "prx/libSceAgcDriver/Execution/include/MetalLoopGuard.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace AgcDriver::Metal {

namespace {

bool IsWord(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

[[noreturn]] void Refuse(const std::string& reason) {
    throw std::runtime_error("Metal loop guard: " + reason);
}

std::string WithoutComments(const std::string& source) {
    std::string text = source;
    for (std::size_t at = 0; at + 1 < text.size(); ++at) {
        if (text[at] == '"') {
            for (++at; at < text.size() && text[at] != '"'; ++at) {
                if (text[at] == '\\') ++at;
            }
        } else if (text[at] == '/' && text[at + 1] == '/') {
            while (at < text.size() && text[at] != '\n') text[at++] = ' ';
        } else if (text[at] == '/' && text[at + 1] == '*') {
            const auto end = text.find("*/", at + 2);
            if (end == std::string::npos) Refuse("a comment without an end");
            for (; at < end + 2; ++at) {
                if (text[at] != '\n') text[at] = ' ';
            }
            --at;
        }
    }
    return text;
}

bool HoldsLoop(std::string_view text) {
    for (const std::string_view word : {"while", "for"}) {
        for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
            const bool starts = at == 0 || !IsWord(text[at - 1]);
            const auto after = at + word.size();
            if (starts && (after == text.size() || !IsWord(text[after]))) return true;
        }
    }
    return false;
}

std::string WithoutDirectives(std::string text) {
    for (std::size_t line = 0; line < text.size();) {
        auto end = text.find('\n', line);
        if (end == std::string::npos) end = text.size();
        const auto first = text.find_first_not_of(" \t", line);
        if (first < end && text[first] == '#') {
            while (end < text.size() && text[end - 1] == '\\') {
                end = text.find('\n', end + 1);
                if (end == std::string::npos) end = text.size();
            }
            if (HoldsLoop(std::string_view(text).substr(line, end - line))) Refuse("a loop inside a preprocessor line");
            for (auto at = line; at < end; ++at) {
                if (text[at] != '\n') text[at] = ' ';
            }
        }
        line = end + 1;
    }
    return text;
}

std::size_t Match(const std::string& text, std::size_t open) {
    const char opens = text[open];
    const char closes = opens == '(' ? ')' : '}';
    std::uint32_t depth = 0;
    for (auto at = open; at < text.size(); ++at) {
        if (text[at] == opens) ++depth;
        if (text[at] == closes && --depth == 0) return at;
    }
    Refuse("a bracket without its partner");
}

char Before(const std::string& text, std::size_t at) {
    while (at != 0) {
        if (std::isspace(static_cast<unsigned char>(text[--at])) == 0) return text[at];
    }
    return '\0';
}

bool NamesVoid(std::string_view head) {
    constexpr std::string_view Word = "void";
    for (auto found = head.find(Word); found != std::string_view::npos; found = head.find(Word, found + 1)) {
        if ((found == 0 || !IsWord(head[found - 1])) && (found + Word.size() == head.size() || !IsWord(head[found + Word.size()]))) return true;
    }
    constexpr std::string_view Condition = "enable_if_t<";
    const auto condition = head.rfind(Condition);
    if (condition == std::string_view::npos) return false;
    std::uint32_t depth = 1;
    for (auto at = condition + Condition.size(); at < head.size() && depth != 0; ++at) {
        if (head[at] == '<') ++depth;
        if (head[at] == '>') --depth;
        if (head[at] == ',' && depth == 1) return false;
    }
    return true;
}

bool ReturnsNothing(const std::string& text, std::size_t body) {
    std::size_t depth = 0;
    auto at = body;
    while (at != 0) {
        --at;
        if (text[at] == ')') ++depth;
        if (text[at] == '(' && --depth == 0) break;
    }
    const auto start = text.find_last_of(";{}", at);
    const auto head = std::string_view(text).substr(start == std::string::npos ? 0 : start + 1, at - (start == std::string::npos ? 0 : start + 1));
    return NamesVoid(head);
}

std::string FunctionName(const std::string& text, std::size_t body) {
    std::size_t depth = 0;
    auto at = body;
    while (at != 0) {
        --at;
        if (text[at] == ')') ++depth;
        if (text[at] == '(' && --depth == 0) break;
    }
    while (at != 0 && std::isspace(static_cast<unsigned char>(text[at - 1])) != 0) --at;
    const auto end = at;
    while (at != 0 && IsWord(text[at - 1])) --at;
    return text.substr(at, end - at);
}

bool Calls(std::string_view text, std::string_view name) {
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        if (at != 0 && IsWord(text[at - 1])) continue;
        const auto next = text.find_first_not_of(" \t\n", at + name.size());
        if (next != std::string_view::npos && text[next] == '(') return true;
    }
    return false;
}

std::vector<std::string> GroupBarrierFunctions(const std::string& text) {
    struct Function {
        std::string name;
        std::string_view body;
        bool waits = false;
    };
    std::vector<Function> functions;
    for (auto open = text.find('{'); open != std::string::npos;) {
        const auto close = Match(text, open);
        if (Before(text, open) == ')') functions.push_back({FunctionName(text, open), std::string_view(text).substr(open, close - open)});
        open = text.find('{', close);
    }
    std::vector<std::string> names{"threadgroup_barrier"};
    for (std::size_t known = 0; known < names.size(); ++known) {
        for (auto& function : functions) {
            if (function.waits || !Calls(function.body, names[known])) continue;
            function.waits = true;
            names.push_back(function.name);
        }
    }
    return names;
}

std::string Prelude(std::uint32_t rounds, std::uint64_t reportAddress, std::uint32_t program) {
    const auto limit = std::to_string(rounds) + "u";
    return "\n#include <metal_stdlib>\n"
        "static inline bool aps5_guard_stop(uint loop)\n{\n"
        "    device metal::atomic_uint* const report = reinterpret_cast<device metal::atomic_uint*>(" + std::to_string(reportAddress) + "ul);\n"
        "    if (metal::atomic_exchange_explicit(report, 1u, metal::memory_order_relaxed) == 0u) {\n"
        "        metal::atomic_store_explicit(report + 2, " + std::to_string(program) + "u, metal::memory_order_relaxed);\n"
        "        metal::atomic_store_explicit(report + 3, loop, metal::memory_order_relaxed);\n"
        "        metal::atomic_store_explicit(report + 4, 1u, metal::memory_order_relaxed);\n"
        "    }\n"
        "    return false;\n"
        "}\n"
        "static inline bool aps5_guard_group(thread uint& spent, uint loop)\n{\n"
        "    device metal::atomic_uint* const report = reinterpret_cast<device metal::atomic_uint*>(" + std::to_string(reportAddress) + "ul);\n"
        "    spent += 1u;\n"
        "    if ((spent & (spent - 1u)) == 0u) metal::atomic_fetch_max_explicit(report + 1, spent, metal::memory_order_relaxed);\n"
        "    return spent <= " + limit + " || aps5_guard_stop(loop);\n"
        "}\n"
        "static inline bool aps5_guard_round(thread uint& spent, uint loop)\n{\n"
        "    if (!aps5_guard_group(spent, loop)) return false;\n"
        "    if ((spent & 255u) != 0u) return true;\n"
        "    device metal::atomic_uint* const report = reinterpret_cast<device metal::atomic_uint*>(" + std::to_string(reportAddress) + "ul);\n"
        "    return metal::atomic_load_explicit(report, metal::memory_order_relaxed) == 0u;\n"
        "}\n";
}

thread_local std::uint64_t programAddress = 0;

}

ProgramAddressScope::ProgramAddressScope(std::uint64_t address) : previous(programAddress) {
    programAddress = address;
}

ProgramAddressScope::~ProgramAddressScope() {
    programAddress = previous;
}

std::uint64_t ProgramAddressScope::Current() {
    return programAddress;
}

std::uint32_t LoopGuardRounds(const char* setting) {
    if (setting == nullptr) return 0;
    char* end = nullptr;
    errno = 0;
    const auto rounds = std::strtoull(setting, &end, 10);
    if (std::isdigit(static_cast<unsigned char>(setting[0])) == 0 || *end != '\0' || errno != 0 || rounds > LongestLoopGuard) Refuse("APS5_METAL_LOOP_GUARD must be a number from 0 to " + std::to_string(LongestLoopGuard));
    return static_cast<std::uint32_t>(rounds);
}

GuardedSource GuardLoops(const std::string& source, std::uint32_t rounds, std::uint64_t reportAddress, std::uint32_t program) {
    const auto text = WithoutDirectives(WithoutComments(source));
    const auto waiting = GroupBarrierFunctions(text);
    const auto line = [&](std::size_t at) { return static_cast<std::uint32_t>(std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at), '\n')) + 1u; };
    GuardedSource result;
    std::multimap<std::size_t, std::string> inserts;
    std::vector<bool> functions;
    std::size_t body = std::string::npos;
    std::size_t bodyDepth = 0;
    bool counted = false;
    const auto wrap = [&](std::size_t first, std::size_t end, bool lanes, bool group) {
        const bool empty = text.find_first_not_of(" \t\n", first) >= end;
        const auto loop = std::to_string(result.lines.size()) + "u)";
        const std::string round = group ? "aps5_guard_group(aps5_group_spent, " + loop : lanes ? "metal::simd_all(aps5_guard_round(aps5_spent, " + loop + ")" : "aps5_guard_round(aps5_spent, " + loop;
        inserts.emplace(first, empty ? " " + round : round + " && (");
        if (!empty) inserts.emplace(end, ")");
        if (!counted) inserts.emplace(body + 1, "\n    uint aps5_spent = 0u;\n    uint aps5_group_spent = 0u;");
        counted = true;
        result.lines.push_back(line(first));
        if (group) ++result.groupLoops;
        else if (lanes) ++result.laneLoops;
    };
    std::vector<std::size_t> opens;
    std::size_t block = 0;
    for (std::size_t at = 0; at < text.size(); ++at) {
        if (text[at] == '{') {
            const bool function = body == std::string::npos && Before(text, at) == ')';
            functions.push_back(function);
            opens.push_back(at);
            if (function) {
                body = at;
                bodyDepth = functions.size();
                counted = false;
            }
            continue;
        }
        if (text[at] == '}') {
            if (functions.empty()) Refuse("a closing brace without its partner");
            if (body != std::string::npos && functions.size() == bodyDepth) {
                if (counted && !ReturnsNothing(text, body)) inserts.emplace(at, "    return {};\n");
                body = std::string::npos;
            }
            functions.pop_back();
            block = opens.back();
            opens.pop_back();
            continue;
        }
        if (!IsWord(text[at])) continue;
        auto end = at;
        while (end < text.size() && IsWord(text[end])) ++end;
        const auto word = std::string_view(text).substr(at, end - at);
        const auto start = at;
        at = end - 1;
        if (word != "while" && word != "for") continue;
        const auto open = text.find_first_not_of(" \t\n", end);
        if (open == std::string::npos || text[open] != '(') Refuse("a loop without its condition");
        if (body == std::string::npos) Refuse("a loop outside a function");
        const auto close = Match(text, open);
        const auto next = text.find_first_not_of(" \t\n", close + 1);
        const bool closesDo = word == "while" && Before(text, start) == '}' && next != std::string::npos && text[next] == ';';
        const auto barrier = [&](std::size_t from, std::size_t to) { return std::string_view(text).substr(from, to - from).find("barrier(") != std::string_view::npos; };
        const auto groups = [&](std::size_t from, std::size_t to) { return std::ranges::any_of(waiting, [&](const std::string& name) { return Calls(std::string_view(text).substr(from, to - from), name); }); };
        const bool lanes = std::string_view(text).substr(open, close - open).find("simd_") != std::string_view::npos;
        if (closesDo) {
            auto condition = text.substr(open + 1, close - open - 1);
            std::erase_if(condition, [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; });
            if (condition != "false") {
                wrap(open + 1, close, lanes || barrier(block, start), groups(block, close));
            }
        } else {
            const auto stop = next != std::string::npos && text[next] == '{' ? Match(text, next) : text.find(';', close);
            const bool together = lanes || barrier(close, stop);
            const bool group = groups(open, stop);
            if (word == "while") {
                wrap(open + 1, close, together, group);
            } else {
                std::vector<std::size_t> parts;
                std::uint32_t depth = 0;
                for (auto scan = open; scan < close; ++scan) {
                    if (text[scan] == '(') ++depth;
                    if (text[scan] == ')') --depth;
                    if (text[scan] == ';' && depth == 1) parts.push_back(scan);
                }
                if (parts.size() != 2) Refuse("a for loop without three parts");
                wrap(parts[0] + 1, parts[1], together, group);
            }
        }
        at = open;
    }
    if (!functions.empty()) Refuse("an opening brace without its partner");
    if (result.lines.empty()) {
        result.text = source;
        return result;
    }
    const auto prelude = Prelude(rounds, reportAddress, program);
    result.text.reserve(source.size() + prelude.size() + inserts.size() * 48);
    result.text = prelude;
    std::size_t from = 0;
    for (const auto& [where, added] : inserts) {
        result.text.append(source, from, where - from);
        result.text += added;
        from = where;
    }
    result.text.append(source, from);
    return result;
}

}
