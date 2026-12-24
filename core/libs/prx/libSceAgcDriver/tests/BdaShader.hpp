#ifndef CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_BDASHADER_HPP
#define CORE_LIBS_PRX_LIBSCEAGCDRIVER_TESTS_BDASHADER_HPP

#include "prx/libSceAgcDriver/Graphics/include/Context.hpp"
#include "BdaAbi.hpp"
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <span>
#include <vector>

struct BdaTestShader {
    std::vector<std::uint32_t> code;
    std::vector<std::byte> push;
    std::uint32_t instruction = 0;
};

inline constexpr std::size_t BdaTestOutputBytes = 64;
inline constexpr std::uint32_t BdaRuntimeAddressWord = 4;
inline constexpr std::uint32_t BdaLaneInputWord = 256;

BdaTestShader MakeBdaReadTestShader(std::uint64_t address, std::uint32_t bits, std::int32_t offset = 0, bool coherent = false);
BdaTestShader MakeBdaSpanReadTestShader(std::uint64_t address, std::int32_t offset, std::uint32_t dwords, std::uint32_t used, bool coherent);
BdaTestShader MakeBdaLaneReadTestShader(std::uint64_t address, std::uint32_t lanes);
BdaTestShader MakeBdaFaultSequenceTestShader(std::initializer_list<ShaderRecompiler::BdaAbi::FaultReason> reasons);
BdaTestShader MakeBdaDwordWriteTestShader(std::uint64_t address, std::span<const std::uint32_t> values);
BdaTestShader MakeBdaStoreTestShader(std::uint64_t address, std::uint32_t value, std::uint32_t bits, bool coherent);
BdaTestShader MakeBdaRuntimeWriteTestShader(std::uint32_t value, std::uint32_t bits, bool coherent);
BdaTestShader MakeBdaStoreLoadTestShader(std::uint64_t store, std::uint64_t load, std::uint32_t value, std::uint32_t bits);
void RunBdaStoreExecutionTests(const AgcDriver::Graphics::Context& context);
void RunBdaFaultSlotExecutionTests(const AgcDriver::Graphics::Context& context);
void RunBdaExecutionTests(const AgcDriver::Graphics::Context& context);
void RunBdaContractTests();

#endif
