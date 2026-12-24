#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_TESTSHADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_TESTSHADER_HPP

#include "MslBackend/MslEmitter.hpp"
#include "Recompiler.hpp"
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline std::vector<std::uint32_t> TestShaderText(std::string_view source, std::uint32_t distinct = 0) {
    ShaderRecompiler::MslProgram program;
    if (distinct != 0) program.source = "#define TEST_SHADER_DISTINCT " + std::to_string(distinct) + "\n";
    program.source += source;
    program.entryPoint = "main0";
    program.storesMemory = false;
    return ShaderRecompiler::PackMslModuleWords(program);
}

inline ShaderRecompiler::ShaderModuleFacts TestVertexFacts(std::vector<std::uint32_t> inputs, std::vector<std::uint32_t> outputs) {
    ShaderRecompiler::ShaderModuleFacts facts;
    facts.exportsPosition = true;
    facts.inputs = std::move(inputs);
    facts.outputs = std::move(outputs);
    return facts;
}

inline ShaderRecompiler::ShaderModuleFacts TestFragmentFacts(std::vector<std::uint32_t> inputs, bool flat = false) {
    ShaderRecompiler::ShaderModuleFacts facts;
    facts.inputs = std::move(inputs);
    facts.outputs = {0u};
    facts.readsProvokingVertex = flat;
    return facts;
}

inline ShaderRecompiler::RecompileResult TestShader(std::string_view source, std::uint64_t variant, ShaderRecompiler::ShaderModuleFacts facts) {
    ShaderRecompiler::RecompileResult result;
    result.msl = TestShaderText(source);
    result.facts = std::move(facts);
    result.variantId = variant;
    return result;
}

#endif
