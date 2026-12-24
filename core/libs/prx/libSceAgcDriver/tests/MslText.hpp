#pragma once

#include "MslBackend/MslEmitter.hpp"
#include "Recompiler.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

inline std::string MslSource(const ShaderRecompiler::RecompileResult& result, const std::string& name) {
    if (result.msl.empty()) throw std::runtime_error(name + ": the program has no Metal text: " + result.mslRefusal);
    return ShaderRecompiler::UnpackMslModuleWords(result.msl.Words()).source;
}

inline std::string MslMain(const std::string& source, const std::string& name) {
    const auto at = source.find(" main0(");
    if (at == std::string::npos) throw std::runtime_error(name + ": the Metal text has no main function");
    return source.substr(at);
}

inline std::size_t CountText(std::string_view text, std::string_view part) {
    std::size_t count = 0;
    for (auto at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) ++count;
    return count;
}

inline std::string ReplaceText(std::string text, std::string_view part, std::string_view replacement) {
    if (part.empty() || text.find(part) == std::string::npos) throw std::runtime_error("the Metal text does not contain " + std::string(part));
    for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + replacement.size())) text.replace(at, part.size(), replacement);
    return text;
}

inline std::vector<std::pair<std::string, std::string>> MslAssignments(std::string_view text) {
    std::vector<std::pair<std::string, std::string>> assignments;
    for (std::size_t begin = 0; begin < text.size();) {
        const auto end = std::min(text.find('\n', begin), text.size());
        auto line = text.substr(begin, end - begin);
        begin = end + 1u;
        line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
        const auto equals = line.find(" = ");
        if (!line.starts_with('v') || !line.ends_with(';') || equals == std::string_view::npos || line.find_first_not_of("0123456789", 1u) != equals) continue;
        assignments.emplace_back(line.substr(0, equals), line.substr(equals + 3u, line.size() - equals - 4u));
    }
    return assignments;
}

inline std::uint64_t MslThreadgroupBytes(std::string_view text) {
    constexpr std::string_view qualifier = "threadgroup ";
    constexpr std::string_view array = "threadgroup uint ";
    std::uint64_t bytes = 0;
    for (std::size_t begin = 0; begin < text.size();) {
        const auto end = std::min(text.find('\n', begin), text.size());
        auto line = text.substr(begin, end - begin);
        begin = end + 1u;
        line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
        if (!line.starts_with(qualifier) || line.substr(0, line.find('=')).find('*') != std::string_view::npos) continue;
        const auto open = line.find('[');
        std::uint64_t dwords = 0;
        if (!line.starts_with(array) || open == std::string_view::npos) throw std::runtime_error("unexpected threadgroup variable: " + std::string(line));
        const auto [rest, error] = std::from_chars(line.data() + open + 1u, line.data() + line.size(), dwords);
        if (error != std::errc{} || std::string_view(rest, line.data() + line.size()) != "];") throw std::runtime_error("unexpected threadgroup array: " + std::string(line));
        bytes += dwords * 4u;
    }
    return bytes;
}

inline std::vector<std::string> MslLiveLines(const std::string& source, const std::string& name) {
    constexpr std::string_view define = "#define APS5_SPEC_";
    constexpr std::string_view condition = "if (APS5_SPEC_";
    constexpr std::string_view selection = "switch (APS5_SPEC_";
    constexpr std::string_view label = "case 0x";
    const auto number = [&](std::string_view text, int base) {
        std::uint32_t value = 0;
        if (std::from_chars(text.data(), text.data() + text.size(), value, base).ec != std::errc{}) throw std::runtime_error(name + ": no number in the Metal text at " + std::string(text));
        return value;
    };
    const auto lines = [](std::string_view text) {
        std::vector<std::string_view> result;
        for (std::size_t begin = 0; begin < text.size();) {
            const auto end = std::min(text.find('\n', begin), text.size());
            result.push_back(text.substr(begin, end - begin));
            begin = end + 1u;
        }
        return result;
    };
    std::map<std::uint32_t, std::uint32_t> values;
    for (const auto line : lines(source)) {
        if (!line.starts_with(define)) continue;
        const auto value = line.find(" 0x", define.size());
        if (value != std::string_view::npos) values.emplace(number(line.substr(define.size()), 10), number(line.substr(value + 3u), 16));
    }
    const auto fixed = [&](std::string_view text) {
        const auto found = values.find(number(text, 10));
        if (found == values.end()) throw std::runtime_error(name + ": the Metal text gives no value for APS5_SPEC_" + std::string(text));
        return found->second;
    };
    const auto text = MslMain(source, name);
    std::vector<std::string> live;
    std::vector<std::size_t> taken;
    struct Selection {
        std::size_t indent = 0;
        std::uint32_t value = 0;
        bool open = false;
    };
    std::vector<Selection> selected;
    std::optional<std::size_t> skipped;
    bool otherwise = false;
    for (const auto line : lines(text)) {
        const auto indent = std::min(line.find_first_not_of(' '), line.size());
        const auto code = line.substr(indent);
        if (skipped) {
            if (indent == *skipped && (code == "}" || (otherwise && code == "} else {"))) skipped.reset();
            continue;
        }
        if (!taken.empty() && taken.back() == indent && code.starts_with("}")) {
            taken.pop_back();
            if (code == "} else {") {
                skipped = indent;
                otherwise = false;
            }
            continue;
        }
        if (code.starts_with(condition) && code.ends_with(" != 0u) {") && code.find(' ', condition.size()) == code.size() - std::string_view(" != 0u) {").size()) {
            if (fixed(code.substr(condition.size())) != 0u) {
                taken.push_back(indent);
            } else {
                skipped = indent;
                otherwise = true;
            }
            continue;
        }
        if (code.starts_with(selection)) selected.push_back({indent, fixed(code.substr(selection.size())), false});
        else if (!selected.empty() && selected.back().indent == indent) {
            if (code.starts_with(label) && number(code.substr(label.size()), 16) != selected.back().value) {
                skipped = indent;
                otherwise = false;
                continue;
            }
            if (code.starts_with(label)) selected.back().open = true;
            else if (code == "}" && selected.back().open) selected.back().open = false;
            else if (code == "}") selected.pop_back();
        }
        live.emplace_back(line);
    }
    return live;
}

inline std::vector<std::string> MslLiveSamples(const std::string& source, const std::string& name) {
    auto samples = MslLiveLines(source, name);
    std::erase_if(samples, [](const std::string& line) { return line.find(".sample(") == std::string::npos; });
    return samples;
}

inline void RequireMslText(const std::string& text, const std::string& wrongText, const std::string& message, const std::function<bool(const std::string&)>& accepts) {
    if (!accepts(text)) throw std::runtime_error(message);
    if (accepts(wrongText)) throw std::runtime_error("the check does not notice a wrong Metal text: " + message);
}
