#pragma once

#include "MslBackend/MslEmitter.hpp"
#include "Recompiler.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

inline std::string MslSource(const ShaderRecompiler::RecompileResult& result, const std::string& name) {
    if (result.msl.empty()) throw std::runtime_error(name + ": the program has no Metal text: " + result.mslRefusal);
    return ShaderRecompiler::UnpackMslModuleWords(result.msl.Words()).source;
}

inline std::string MslMain(const std::string& source, const std::string& name) {
    const auto at = source.rfind(" main0(");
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

inline void RequireMslText(const std::string& text, const std::string& wrongText, const std::string& message, const std::function<bool(const std::string&)>& accepts) {
    if (!accepts(text)) throw std::runtime_error(message);
    if (accepts(wrongText)) throw std::runtime_error("the check does not notice a wrong Metal text: " + message);
}
