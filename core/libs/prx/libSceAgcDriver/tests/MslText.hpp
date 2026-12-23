#pragma once

#include "MslBackend/MslEmitter.hpp"
#include "Recompiler.hpp"

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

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

inline void RequireMslText(const std::string& text, const std::string& wrongText, const std::string& message, const std::function<bool(const std::string&)>& accepts) {
    if (!accepts(text)) throw std::runtime_error(message);
    if (accepts(wrongText)) throw std::runtime_error("the check does not notice a wrong Metal text: " + message);
}
