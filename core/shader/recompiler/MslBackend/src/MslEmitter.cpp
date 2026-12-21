#include "MslBackend/MslEmitter.hpp"
#include "IntermediateRepresentation/IrBlock.hpp"
#include "IntermediateRepresentation/IrOpcode.hpp"
#include "IntermediateRepresentation/IrValue.hpp"
#include "RdnaDecoder/RdnaDescriptorFormat.hpp"
#include "RdnaDecoder/RdnaInstructionDecoder.hpp"
#include "RuntimeAbi.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string_view>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Prelude = R"(#include <metal_stdlib>
using namespace metal;
#pragma clang diagnostic ignored "-Wunused-variable"

template<typename T>
T spvFAdd(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(T(1), l, r);
}

template<typename T>
T spvFSub(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(T(-1), r, l);
}

template<typename T>
T spvFMul(T l, T r)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(l, r, T(-0.0));
}

static inline float aps5_fma(float a, float b, float c)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return fma(a, b, c);
}

static inline bool aps5_nan_bits(uint bits)
{
    return (bits & 0x7fffffffu) > 0x7f800000u;
}

static inline bool aps5_ordered(float l, float r)
{
    return (as_type<uint>(l) & 0x7fffffffu) <= 0x7f800000u && (as_type<uint>(r) & 0x7fffffffu) <= 0x7f800000u;
}

static inline float aps5_fminmax(float l, float r, bool maximum)
{
    const uint lb = as_type<uint>(l);
    const uint rb = as_type<uint>(r);
    const bool numeric = maximum ? l >= r : l < r;
    const uint ordered = numeric ? lb : rb;
    const bool bothZero = (lb & 0x7fffffffu) == 0u && (rb & 0x7fffffffu) == 0u;
    const uint zeroBits = maximum ? (lb & rb) : (lb | rb);
    const uint numericBits = bothZero ? zeroBits : ordered;
    return as_type<float>(aps5_nan_bits(rb) ? lb : numericBits);
}

static inline uint aps5_find_umsb(uint value)
{
    return value == 0u ? 0xffffffffu : 31u - clz(value);
}

static inline uint aps5_find_ilsb(uint value)
{
    return value == 0u ? 0xffffffffu : ctz(value);
}

struct aps5_descriptor
{
    uint records;
    uint stride;
    uint word3;
    bool swizzle;
    uint index;
    bool valid;
};

static inline aps5_descriptor aps5_buffer_descriptor(uint w0, uint baseHigh, uint w2, uint word1, uint word3, uint index)
{
    aps5_descriptor d;
    d.records = w2;
    d.stride = extract_bits(word1, 16u, 14u);
    d.word3 = word3;
    d.swizzle = d.stride != 0u && extract_bits(word1, 31u, 1u) != 0u;
    d.index = index;
    d.valid = w2 != 0u && (w0 != 0u || extract_bits(baseHigh, 0u, 16u) != 0u);
    return d;
}

static inline uint2 aps5_byte_address(aps5_descriptor d, uint offset, uint soffset, uint bytes)
{
    const uint indexShift = extract_bits(d.word3, 21u, 2u) + 3u;
    const uint indices = 1u << indexShift;
    const uint indexMsb = d.index >> indexShift;
    const uint indexLsb = d.index & (indices - 1u);
    const uint swizzled = (indexMsb * d.stride + (offset & ~3u)) * indices + ((indexLsb << 2u) + (offset & 3u));
    const uint linear = d.index * d.stride + offset;
    const uint byteAddress = (d.swizzle ? swizzled : linear) + soffset;
    const uint mode = extract_bits(d.word3, 28u, 2u);
    const bool indexInBounds = d.index < d.records;
    const bool structured = indexInBounds && offset < d.stride;
    const uint rawRecords = d.records - soffset;
    const bool fitsStride = d.stride >= bytes && offset <= d.stride - bytes;
    const bool fitsRaw = rawRecords >= bytes && offset <= rawRecords - bytes;
    const bool raw = soffset <= d.records && (d.swizzle ? (d.index < rawRecords && fitsStride) : fitsRaw);
    bool inBounds = mode == 0u ? structured : indexInBounds;
    inBounds = mode < 2u ? inBounds : (mode == 2u ? d.records != 0u : raw);
    inBounds = d.valid && extract_bits(d.word3, 12u, 7u) != 0u && inBounds;
    return uint2(byteAddress, inBounds ? 1u : 0u);
}

struct aps5_buffer
{
    device uint* data;
    uint length;
    uint byteOffset;
    uint misalignment;
};

static inline uint aps5_read_dword(aps5_buffer b, uint address, bool enable)
{
    const uint index = (address >> 2u) + (b.byteOffset >> 2u);
    const bool unaligned = b.misalignment != 0u;
    const uint next = index + 1u;
    const uint last = unaligned ? next : index;
    if (!(enable && last < b.length)) return 0u;
    const uint shift = b.misalignment << 3u;
    const uint low = b.data[index] >> shift;
    const uint high = unaligned ? b.data[next] << (32u - shift) : 0u;
    return low | high;
}

static inline void aps5_update(device uint* word, uint mask, uint replacement)
{
    device atomic_uint* target = reinterpret_cast<device atomic_uint*>(word);
    uint old = atomic_load_explicit(target, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(target, &old, (old & ~mask) | replacement, memory_order_relaxed, memory_order_relaxed)) {
    }
}

static inline void aps5_write_dword(aps5_buffer b, uint address, uint value)
{
    const uint index = (address >> 2u) + (b.byteOffset >> 2u);
    const bool unaligned = b.misalignment != 0u;
    const uint next = index + 1u;
    const uint last = unaligned ? next : index;
    if (!(last < b.length)) return;
    if (!unaligned) {
        b.data[index] = value;
        return;
    }
    const uint shift = b.misalignment << 3u;
    const uint remaining = 32u - shift;
    aps5_update(b.data + index, 0xffffffffu << shift, value << shift);
    aps5_update(b.data + next, 0xffffffffu >> remaining, value >> remaining);
}

)";

std::string Hex(std::uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof(text), "0x%xu", static_cast<unsigned>(value));
    return text;
}

std::string Decimal(std::uint32_t value) {
    return std::to_string(value);
}

std::string Spec(std::uint32_t id) {
    return "APS5_SPEC_" + Decimal(id);
}

std::string TypeName(IrType type) {
    switch (type) {
    case IrType::U1: return "bool";
    case IrType::U8:
    case IrType::U16:
    case IrType::U32:
    case IrType::S32: return "uint";
    case IrType::F32: return "float";
    case IrType::U64:
    case IrType::Vec2U32: return "uint2";
    case IrType::Vec3U32: return "uint3";
    case IrType::Vec4U32: return "uint4";
    case IrType::Vec2F32: return "float2";
    default: throw MslNotYet("value type " + Decimal(static_cast<std::uint32_t>(type)));
    }
}

std::string Zero(IrType type) {
    return TypeName(type) + "(0)";
}

class Emitter {
public:
    Emitter(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const SpirvTargetOptions& target) : program(program), inputInfo(inputInfo), bindings(bindings), target(target) {}

    MslProgram Emit() {
        CheckProgram();
        for (std::size_t index = 0; index < program.BlockOrder().size(); ++index) {
            for (const IrValue* instruction : program.BlockOrder()[index]->Instructions()) EmitInstruction(*instruction);
        }
        MslProgram result;
        result.entryPoint = "main0";
        result.workgroup = workgroup;
        result.source.reserve(Prelude.size() + body.size() + 2048);
        result.source += Prelude;
        result.source += Definitions();
        result.source += "kernel void main0(";
        result.source += Parameters();
        result.source += ")\n{\n";
        result.source += body;
        result.source += "}\n";
        return result;
    }

private:
    const IrProgram& program;
    const ShaderStageInputInfo& inputInfo;
    const CompiledBindingLayout& bindings;
    const SpirvTargetOptions& target;
    std::array<std::uint32_t, 3> workgroup{1, 1, 1};
    std::string body;
    std::set<std::uint32_t> dispatchSpecs;
    std::map<std::uint32_t, std::uint32_t> usedBindings;
    bool usesPush = false;
    bool usesSet = false;
    bool usesGroup = false;
    bool usesLocal = false;
    bool usesIndex = false;
    bool usesGlobal = false;
    bool usesLane = false;
    bool usesOrigin = false;
    bool singleLaneHost = false;

    void CheckProgram() {
        if (program.Resources().stage != IrShaderStage::Compute || target.meshAsCompute) throw MslNotYet("stage other than compute");
        if (!program.Resources().srtPlanComplete || !program.Resources().resourceTrackingComplete || !program.Metadata().shaderInfoComplete || !program.Metadata().bindingLayoutComplete) throw std::runtime_error("MSL emitter requires a fully planned native shader program");
        ValidateProgram(program, true);
        if (target.registrationModules) throw MslNotYet("registration modules");
        if (program.Info().usesDma || program.Info().usesFaultBuffer) throw MslNotYet("BDA access or fault buffer");
        if (program.Metadata().splitState) throw MslNotYet("split state");
        const auto* compute = inputInfo.compute;
        if (compute == nullptr) throw std::runtime_error("MSL emitter: compute input info is missing");
        workgroup = {compute->threadsNum[0] != 0u ? compute->threadsNum[0] : 1u, compute->threadsNum[1] != 0u ? compute->threadsNum[1] : 1u, compute->threadsNum[2] != 0u ? compute->threadsNum[2] : 1u};
        singleLaneHost = target.subgroupSize == 1u || target.subgroupStages == 0u;
        const auto& order = program.BlockOrder();
        const auto& blocks = program.Metadata().blockInfo;
        if (order.size() != blocks.size()) throw std::runtime_error("MSL emitter: block order and block info disagree");
        if (order.size() != 2u) throw MslNotYet("control flow");
        if (blocks[0].terminator.kind != TerminatorKind::Branch || blocks[1].terminator.kind != TerminatorKind::Return || blocks[0].terminator.loopHeader || blocks[1].terminator.loopHeader) throw MslNotYet("control flow");
    }

    std::string Name(const IrValue& value) const {
        return "v" + Decimal(value.Id());
    }

    std::string Literal(const IrValue& value) const {
        switch (value.Type()) {
        case IrType::U1: return value.ImmediateBool() ? "true" : "false";
        case IrType::U8: return Hex(value.ImmediateU8());
        case IrType::U16: return Hex(value.ImmediateU16());
        case IrType::U32:
        case IrType::S32: return Hex(value.ImmediateU32());
        case IrType::F32: return "as_type<float>(" + Hex(std::bit_cast<std::uint32_t>(value.ImmediateF32())) + ")";
        case IrType::U64: {
            const auto bits = value.ImmediateU64();
            return "uint2(" + Hex(static_cast<std::uint32_t>(bits)) + ", " + Hex(static_cast<std::uint32_t>(bits >> 32u)) + ")";
        }
        default: throw MslNotYet("immediate of type " + Decimal(static_cast<std::uint32_t>(value.Type())));
        }
    }

    std::string Arg(const IrValue& instruction, std::size_t index) const {
        const IrValue* argument = instruction.Argument(index)->Resolve();
        if (argument->HasImmediate()) return Literal(*argument);
        if (argument->Opcode() == IrOpcode::Void) throw MslNotYet("operand without a value");
        return Name(*argument);
    }

    const MemoryInfo& Memory(const IrValue& instruction) const {
        const auto index = instruction.Flags<MemoryFlags>().index;
        const auto& infos = program.Resources().memoryInfo;
        if (index >= infos.size()) throw std::runtime_error("MSL emitter: memory info index out of range");
        return infos[index];
    }

    void Line(const std::string& text) {
        body += "    ";
        body += text;
        body += '\n';
    }

    void Define(const IrValue& instruction, const std::string& expression) {
        Line("const " + TypeName(instruction.Type()) + " " + Name(instruction) + " = " + expression + ";");
    }

    std::string Exact(const std::string& helper, const std::string& left, const std::string& right, const char* plain) const {
        if (target.contractFloat) return "(" + left + " " + plain + " " + right + ")";
        return helper + "(" + left + ", " + right + ")";
    }

    std::string FAdd(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(1.0f, " + left + ", " + right + ")";
        return Exact("spvFAdd", left, right, "+");
    }

    std::string FSub(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(-1.0f, " + right + ", " + left + ")";
        return Exact("spvFSub", left, right, "-");
    }

    std::string FMul(const std::string& left, const std::string& right) const {
        if (target.fusedExactArithmetic) return "aps5_fma(" + left + ", " + right + ", -0.0f)";
        return Exact("spvFMul", left, right, "*");
    }

    std::string Binary(const IrValue& instruction, const char* op) const {
        return "(" + Arg(instruction, 0) + " " + op + " " + Arg(instruction, 1) + ")";
    }

    std::string Signed(const std::string& value) const {
        return "as_type<int>(" + value + ")";
    }

    std::string Unsigned(const std::string& value) const {
        return "as_type<uint>(" + value + ")";
    }

    std::string MinMax(const std::string& left, const std::string& right, bool isSigned, bool maximum) const {
        const auto condition = isSigned ? "(" + Signed(left) + (maximum ? " > " : " < ") + Signed(right) + ")" : "(" + left + (maximum ? " > " : " < ") + right + ")";
        return "(" + condition + " ? " + left + " : " + right + ")";
    }

    std::string FMinMax(const IrValue& instruction, std::size_t left, std::size_t right, bool maximum) const {
        const IrValue* lhs = instruction.Argument(left)->Resolve();
        if (maximum && lhs->HasImmediate() && lhs->Type() == IrType::F32 && std::bit_cast<std::uint32_t>(lhs->ImmediateF32()) == 0u) {
            const auto rhs = Arg(instruction, right);
            return "((" + rhs + " > " + Literal(*lhs) + ") ? " + rhs + " : " + Literal(*lhs) + ")";
        }
        return "aps5_fminmax(" + Arg(instruction, left) + ", " + Arg(instruction, right) + ", " + (maximum ? "true" : "false") + ")";
    }

    std::string ShaderDataDword(std::uint32_t dword) {
        const IrBindingLayout& layout = program.Metadata().bindings;
        if (layout.UsesPushData()) {
            usesPush = true;
            return "aps5_push[" + Spec(PipelineSpecialization::PushDataOffset) + " + " + Hex(dword) + "]";
        }
        return "APS5_BUFFER_0_" + UseBinding(RuntimeAbi::Binding::ShaderData, 0) + "(0)[" + Hex(dword) + "]";
    }

    std::string UseBinding(RuntimeAbi::Binding kind, std::uint32_t element) {
        usesSet = true;
        auto& last = usedBindings[static_cast<std::uint32_t>(kind)];
        last = std::max(last, element);
        return Decimal(static_cast<std::uint32_t>(kind));
    }

    std::string SubgroupLane() {
        if (singleLaneHost) return "0u";
        if (program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            return "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        }
        usesLane = true;
        return "aps5_lane";
    }

    std::string Builtin(std::uint32_t kind, std::uint32_t component) {
        if (component > 2u) throw std::runtime_error("MSL emitter: builtin component out of range");
        const char* axis = component == 0u ? ".x" : component == 1u ? ".y" : ".z";
        switch (static_cast<StageInputKind>(kind)) {
        case StageInputKind::LocalInvocationIndex:
            usesIndex = true;
            return "aps5_index";
        case StageInputKind::LocalInvocationId:
            usesLocal = true;
            return std::string("aps5_local") + axis;
        case StageInputKind::WorkgroupId: {
            usesGroup = true;
            usesOrigin = true;
            dispatchSpecs.insert(PipelineSpecialization::WorkgroupOffsetBase + component);
            return std::string("((aps5_group") + axis + " + aps5_origin" + axis + ") + " + Spec(PipelineSpecialization::WorkgroupOffsetBase + component) + ")";
        }
        case StageInputKind::GlobalInvocationId: {
            usesGlobal = true;
            usesOrigin = true;
            dispatchSpecs.insert(PipelineSpecialization::WorkgroupOffsetBase + component);
            const auto size = Hex(workgroup[component]);
            return std::string("((aps5_global") + axis + " + aps5_origin" + axis + " * " + size + ") + " + Spec(PipelineSpecialization::WorkgroupOffsetBase + component) + " * " + size + ")";
        }
        case StageInputKind::DispatchThreadLimit:
            return ShaderDataDword(program.Metadata().bindings.DispatchThreadLimitDword() + component);
        default:
            throw MslNotYet("builtin " + Decimal(kind));
        }
    }

    std::string UserData(const IrValue& instruction) {
        const auto registerIndex = instruction.Argument(0)->Resolve()->Register().index;
        const auto& registers = program.Metadata().bindings.userDataRegisters;
        const auto found = std::lower_bound(registers.begin(), registers.end(), registerIndex);
        if (found == registers.end() || *found != registerIndex) return "0x0u";
        return ShaderDataDword(static_cast<std::uint32_t>(found - registers.begin()));
    }

    std::uint32_t BufferElement(std::uint32_t resource) const {
        for (const auto& descriptor : program.Metadata().bindings.descriptors) {
            if (descriptor.kind != RuntimeAbi::Binding::Buffers) continue;
            const auto found = std::find(descriptor.resources.begin(), descriptor.resources.end(), resource);
            if (found == descriptor.resources.end()) throw std::runtime_error("MSL emitter: buffer resource " + Decimal(resource) + " is absent from its descriptor group");
            return static_cast<std::uint32_t>(found - descriptor.resources.begin());
        }
        throw std::runtime_error("MSL emitter: the buffer descriptor group was not allocated");
    }

    std::string MemoryByteOffset(std::uint32_t element) {
        const IrBindingLayout& layout = program.Metadata().bindings;
        if (element >= layout.memoryOffsetCount) throw std::runtime_error("MSL emitter: buffer element without a memory offset");
        return "((" + ShaderDataDword(layout.memoryOffsetDword + element / 4u) + " >> " + Decimal((element % 4u) * 8u) + "u) & 0xffu)";
    }

    void CheckBuffer(const IrValue& instruction, const MemoryInfo& memory) const {
        if (memory.kind != ResourceKind::Buffer) throw MslNotYet("buffer access of resource kind " + Decimal(static_cast<std::uint32_t>(memory.kind)));
        if (memory.gpuDescriptor) throw MslNotYet("buffer through a GPU descriptor");
        if (memory.formatted) throw MslNotYet("formatted buffer access");
        if (memory.coherent) throw MslNotYet("coherent buffer access");
        if (memory.dataBits != 32u) throw MslNotYet("buffer access of " + Decimal(memory.dataBits) + " bits");
        const IrValue* handle = instruction.Argument(0)->Resolve();
        if (handle->Opcode() != IrOpcode::GetBufferResource || handle->ArgumentCount() != 4u) throw MslNotYet("buffer handle that is not a four-dword V#");
    }

    std::string BufferSetup(const IrValue& instruction, const MemoryInfo& memory, const std::string& prefix) {
        const IrValue& handle = *instruction.Argument(0)->Resolve();
        const auto first = PipelineSpecialization::BufferBase + memory.resource * PipelineSpecialization::BufferWords;
        const auto element = BufferElement(memory.resource);
        const auto binding = UseBinding(RuntimeAbi::Binding::Buffers, element);
        const bool gcn = GcnGuestShaders();
        const auto baseHigh = gcn ? "(" + Arg(handle, 1) + " & " + Hex(GcnBufferWord1Mask) + ")" : Arg(handle, 1);
        std::string lane;
        if (program.WaveSize() > target.subgroupSize) {
            usesIndex = true;
            lane = "(aps5_index & " + Hex(program.WaveSize() - 1u) + ")";
        } else {
            lane = SubgroupLane();
        }
        std::string text;
        text += "const uint " + prefix + "word3 = " + Spec(first + 1u) + ";\n";
        text += "        const uint " + prefix + "index = " + Arg(instruction, 1) + " + (extract_bits(" + prefix + "word3, 23u, 1u) != 0u ? " + lane + " : 0u);\n";
        text += "        const aps5_descriptor " + prefix + "d = aps5_buffer_descriptor(" + Arg(handle, 0) + ", " + baseHigh + ", " + Arg(handle, 2) + ", " + Spec(first) + ", " + prefix + "word3, " + prefix + "index);\n";
        text += "        aps5_buffer " + prefix + "b;\n";
        text += "        " + prefix + "b.data = APS5_BUFFER_0_" + binding + "(" + Hex(element) + ");\n";
        text += "        " + prefix + "b.length = APS5_BUFFER_BYTES_0_" + binding + "(" + Hex(element) + ") >> 2u;\n";
        text += "        " + prefix + "b.byteOffset = " + MemoryByteOffset(element) + ";\n";
        text += "        " + prefix + "b.misalignment = " + Spec(first + 3u) + ";";
        return text;
    }

    void BufferLoad(const IrValue& instruction, std::uint32_t components) {
        const auto& memory = Memory(instruction);
        CheckBuffer(instruction, memory);
        const auto name = Name(instruction);
        const auto prefix = name + "_";
        Line(TypeName(instruction.Type()) + " " + name + " = " + Zero(instruction.Type()) + ";");
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        Line("    " + BufferSetup(instruction, memory, prefix));
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto address = prefix + "a" + Decimal(component);
            Line("    const uint2 " + address + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", 4u);");
            const auto target = components == 1u ? name : name + "." + "xyzw"[component];
            Line("    " + target + " = aps5_read_dword(" + prefix + "b, " + address + ".x, " + address + ".y != 0u);");
        }
        Line("}");
    }

    void BufferStore(const IrValue& instruction, std::uint32_t components) {
        const auto& memory = Memory(instruction);
        CheckBuffer(instruction, memory);
        const auto prefix = "s" + Decimal(instruction.Id()) + "_";
        const auto data = Arg(instruction, instruction.ArgumentCount() - 2u);
        Line("if (" + Arg(instruction, instruction.ArgumentCount() - 1u) + ") {");
        Line("    " + BufferSetup(instruction, memory, prefix));
        for (std::uint32_t component = 0; component < components; ++component) {
            const auto address = prefix + "a" + Decimal(component);
            const auto value = components == 1u ? data : data + "." + "xyzw"[component];
            Line("    const uint2 " + address + " = aps5_byte_address(" + prefix + "d, " + Arg(instruction, 2) + " + " + Hex(memory.offset + component * 4u) + ", " + Arg(instruction, 3) + ", 4u);");
            Line("    if (" + address + ".y != 0u) aps5_write_dword(" + prefix + "b, " + address + ".x, " + value + ");");
        }
        Line("}");
    }

    std::string Shift64(const IrValue& instruction, const char* op) const {
        const IrValue* amount = instruction.Argument(1)->Resolve();
        if (!amount->HasImmediate() || amount->ImmediateU32() >= 64u) throw MslNotYet("64-bit shift by a variable or out-of-range amount");
        const auto value = "as_type<ulong>(" + Arg(instruction, 0) + ")";
        if (std::string_view(op) == ">>>") return "as_type<uint2>(as_type<ulong>(as_type<long>(" + value + ") >> " + Decimal(amount->ImmediateU32()) + "))";
        return "as_type<uint2>(" + value + " " + op + " " + Decimal(amount->ImmediateU32()) + "ul)";
    }

    std::string Long(const IrValue& instruction, std::size_t index) const {
        return "as_type<ulong>(" + Arg(instruction, index) + ")";
    }

    void EmitInstruction(const IrValue& instruction) {
        const auto a = [&](std::size_t index) { return Arg(instruction, index); };
        switch (instruction.Opcode()) {
        case IrOpcode::Identity:
        case IrOpcode::Void:
        case IrOpcode::ControlNop:
        case IrOpcode::Waitcnt:
        case IrOpcode::InstPrefetch:
        case IrOpcode::GetBufferResource:
            return;
        case IrOpcode::UndefU1:
        case IrOpcode::UndefU8:
        case IrOpcode::UndefU16:
        case IrOpcode::UndefU32:
        case IrOpcode::UndefU64:
            return Define(instruction, Zero(instruction.Type()));
        case IrOpcode::GetUserData: return Define(instruction, UserData(instruction));
        case IrOpcode::GetBuiltin: return Define(instruction, Builtin(instruction.Argument(0)->Resolve()->ImmediateU32(), instruction.Argument(1)->Resolve()->ImmediateU32()));
        case IrOpcode::LaneId: return Define(instruction, SubgroupLane());
        case IrOpcode::BitCastU32F32: return Define(instruction, Unsigned(a(0)));
        case IrOpcode::BitCastF32U32: return Define(instruction, "as_type<float>(" + a(0) + ")");
        case IrOpcode::ConvertU16U32: return Define(instruction, "(" + a(0) + " & 0xffffu)");
        case IrOpcode::ConvertU8U32: return Define(instruction, "(" + a(0) + " & 0xffu)");
        case IrOpcode::ConvertU32U16:
        case IrOpcode::ConvertU32U8: return Define(instruction, a(0));
        case IrOpcode::ConvertS32F32: return Define(instruction, Unsigned("int(" + a(0) + ")"));
        case IrOpcode::ConvertU32F32: return Define(instruction, "uint(" + a(0) + ")");
        case IrOpcode::ConvertF32S32: return Define(instruction, "float(" + Signed(a(0)) + ")");
        case IrOpcode::ConvertF32U32: return Define(instruction, "float(" + a(0) + ")");
        case IrOpcode::CompositeConstructU64:
        case IrOpcode::CompositeConstructU32x2: return Define(instruction, "uint2(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::CompositeConstructU32x3: return Define(instruction, "uint3(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::CompositeConstructU32x4: return Define(instruction, "uint4(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + a(3) + ")");
        case IrOpcode::CompositeConstructF32x2: return Define(instruction, "float2(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::CompositeExtractU64:
        case IrOpcode::CompositeExtractU32x2:
        case IrOpcode::CompositeExtractU32x3:
        case IrOpcode::CompositeExtractU32x4: {
            const auto index = instruction.Argument(1)->Resolve()->ImmediateU32();
            if (index > 3u) throw std::runtime_error("MSL emitter: composite index out of range");
            return Define(instruction, a(0) + "[" + Decimal(index) + "]");
        }
        case IrOpcode::BitFieldInsert: return Define(instruction, "insert_bits(" + a(0) + ", " + a(1) + ", " + a(2) + ", " + a(3) + ")");
        case IrOpcode::BitFieldUExtract: return Define(instruction, "extract_bits(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::BitFieldSExtract: return Define(instruction, Unsigned("extract_bits(" + Signed(a(0)) + ", " + a(1) + ", " + a(2) + ")"));
        case IrOpcode::SelectU1:
        case IrOpcode::SelectU32:
        case IrOpcode::SelectF32: return Define(instruction, "(" + a(0) + " ? " + a(1) + " : " + a(2) + ")");
        case IrOpcode::IAdd32: return Define(instruction, Binary(instruction, "+"));
        case IrOpcode::ISub32: return Define(instruction, Binary(instruction, "-"));
        case IrOpcode::IMul32: return Define(instruction, Binary(instruction, "*"));
        case IrOpcode::UDiv32: return Define(instruction, Binary(instruction, "/"));
        case IrOpcode::IAddCarry32: return Define(instruction, "uint2(" + a(0) + " + " + a(1) + ", (" + a(0) + " + " + a(1) + ") < " + a(0) + " ? 1u : 0u)");
        case IrOpcode::IAdd64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " + " + Long(instruction, 1) + ")");
        case IrOpcode::ISub64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " - " + Long(instruction, 1) + ")");
        case IrOpcode::IMul64: return Define(instruction, "as_type<uint2>(" + Long(instruction, 0) + " * " + Long(instruction, 1) + ")");
        case IrOpcode::SMulHi: return Define(instruction, Unsigned("mulhi(" + Signed(a(0)) + ", " + Signed(a(1)) + ")"));
        case IrOpcode::UMulHi: return Define(instruction, "mulhi(" + a(0) + ", " + a(1) + ")");
        case IrOpcode::IAbs32: return Define(instruction, "(" + Signed(a(0)) + " < 0 ? (0u - " + a(0) + ") : " + a(0) + ")");
        case IrOpcode::ShiftLeftLogical32: return Define(instruction, Binary(instruction, "<<"));
        case IrOpcode::ShiftRightLogical32: return Define(instruction, Binary(instruction, ">>"));
        case IrOpcode::ShiftRightArithmetic32: return Define(instruction, Unsigned("(" + Signed(a(0)) + " >> " + a(1) + ")"));
        case IrOpcode::ShiftLeftLogical64: return Define(instruction, Shift64(instruction, "<<"));
        case IrOpcode::ShiftRightLogical64: return Define(instruction, Shift64(instruction, ">>"));
        case IrOpcode::ShiftRightArithmetic64: return Define(instruction, Shift64(instruction, ">>>"));
        case IrOpcode::BitwiseAnd32: return Define(instruction, Binary(instruction, "&"));
        case IrOpcode::BitwiseAnd64: return Define(instruction, Binary(instruction, "&"));
        case IrOpcode::BitwiseOr32: return Define(instruction, Binary(instruction, "|"));
        case IrOpcode::BitwiseXor32: return Define(instruction, Binary(instruction, "^"));
        case IrOpcode::BitwiseNot32: return Define(instruction, "(~" + a(0) + ")");
        case IrOpcode::BitReverse32: return Define(instruction, "reverse_bits(" + a(0) + ")");
        case IrOpcode::BitCount32: return Define(instruction, "popcount(" + a(0) + ")");
        case IrOpcode::BitCount64: return Define(instruction, "(popcount(" + a(0) + ".x) + popcount(" + a(0) + ".y))");
        case IrOpcode::FindUMsb32: return Define(instruction, "aps5_find_umsb(" + a(0) + ")");
        case IrOpcode::FindUMsb64: return Define(instruction, "(" + a(0) + ".y != 0u ? aps5_find_umsb(" + a(0) + ".y) + 32u : aps5_find_umsb(" + a(0) + ".x))");
        case IrOpcode::FindILsb32: return Define(instruction, "aps5_find_ilsb(" + a(0) + ")");
        case IrOpcode::SMin32: return Define(instruction, MinMax(a(0), a(1), true, false));
        case IrOpcode::SMax32: return Define(instruction, MinMax(a(0), a(1), true, true));
        case IrOpcode::UMin32: return Define(instruction, MinMax(a(0), a(1), false, false));
        case IrOpcode::UMax32: return Define(instruction, MinMax(a(0), a(1), false, true));
        case IrOpcode::SMinTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), true, false), a(2), true, false));
        case IrOpcode::SMaxTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), true, true), a(2), true, true));
        case IrOpcode::UMinTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), false, false), a(2), false, false));
        case IrOpcode::UMaxTri32: return Define(instruction, MinMax(MinMax(a(0), a(1), false, true), a(2), false, true));
        case IrOpcode::SMedTri32:
        case IrOpcode::UMedTri32: {
            const bool isSigned = instruction.Opcode() == IrOpcode::SMedTri32;
            const auto minimum = MinMax(MinMax(a(0), a(1), isSigned, false), a(2), isSigned, false);
            const auto maximum = MinMax(MinMax(a(0), a(1), isSigned, true), a(2), isSigned, true);
            return Define(instruction, "(((" + a(0) + " + " + a(1) + ") + " + a(2) + ") - " + minimum + " - " + maximum + ")");
        }
        case IrOpcode::SLessThan32: return Define(instruction, "(" + Signed(a(0)) + " < " + Signed(a(1)) + ")");
        case IrOpcode::SLessThanEqual32: return Define(instruction, "(" + Signed(a(0)) + " <= " + Signed(a(1)) + ")");
        case IrOpcode::SGreaterThan32: return Define(instruction, "(" + Signed(a(0)) + " > " + Signed(a(1)) + ")");
        case IrOpcode::SGreaterThanEqual32: return Define(instruction, "(" + Signed(a(0)) + " >= " + Signed(a(1)) + ")");
        case IrOpcode::ULessThan32: return Define(instruction, Binary(instruction, "<"));
        case IrOpcode::ULessThanEqual32: return Define(instruction, Binary(instruction, "<="));
        case IrOpcode::UGreaterThan32: return Define(instruction, Binary(instruction, ">"));
        case IrOpcode::UGreaterThanEqual32: return Define(instruction, Binary(instruction, ">="));
        case IrOpcode::IEqual32: return Define(instruction, Binary(instruction, "=="));
        case IrOpcode::INotEqual32: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::IEqual64: return Define(instruction, "all(" + a(0) + " == " + a(1) + ")");
        case IrOpcode::INotEqual64: return Define(instruction, "any(" + a(0) + " != " + a(1) + ")");
        case IrOpcode::ULessThan64: return Define(instruction, "(" + Long(instruction, 0) + " < " + Long(instruction, 1) + ")");
        case IrOpcode::UGreaterThan64: return Define(instruction, "(" + Long(instruction, 0) + " > " + Long(instruction, 1) + ")");
        case IrOpcode::SLessThan64: return Define(instruction, "(as_type<long>(" + a(0) + ") < as_type<long>(" + a(1) + "))");
        case IrOpcode::LogicalOr: return Define(instruction, Binary(instruction, "||"));
        case IrOpcode::LogicalAnd: return Define(instruction, Binary(instruction, "&&"));
        case IrOpcode::LogicalXor: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::LogicalNot: return Define(instruction, "(!" + a(0) + ")");
        case IrOpcode::FPOrdEqual32: return Define(instruction, Binary(instruction, "=="));
        case IrOpcode::FPUnordEqual32: return Define(instruction, "(!aps5_ordered(" + a(0) + ", " + a(1) + ") || " + a(0) + " == " + a(1) + ")");
        case IrOpcode::FPOrdNotEqual32: return Define(instruction, "(" + a(0) + " != " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordNotEqual32: return Define(instruction, Binary(instruction, "!="));
        case IrOpcode::FPOrdLessThan32: return Define(instruction, "(" + a(0) + " < " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordLessThan32: return Define(instruction, "(!(" + a(0) + " >= " + a(1) + "))");
        case IrOpcode::FPOrdGreaterThan32: return Define(instruction, "(" + a(0) + " > " + a(1) + " && aps5_ordered(" + a(0) + ", " + a(1) + "))");
        case IrOpcode::FPUnordGreaterThan32: return Define(instruction, "(!(" + a(0) + " <= " + a(1) + "))");
        case IrOpcode::FPOrdLessThanEqual32: return Define(instruction, Binary(instruction, "<="));
        case IrOpcode::FPUnordLessThanEqual32: return Define(instruction, "(!(" + a(0) + " > " + a(1) + "))");
        case IrOpcode::FPOrdGreaterThanEqual32: return Define(instruction, Binary(instruction, ">="));
        case IrOpcode::FPUnordGreaterThanEqual32: return Define(instruction, "(!(" + a(0) + " < " + a(1) + "))");
        case IrOpcode::FPIsNan32: return Define(instruction, "aps5_nan_bits(" + Unsigned(a(0)) + ")");
        case IrOpcode::FPAdd32: return Define(instruction, FAdd(a(0), a(1)));
        case IrOpcode::FPSub32: return Define(instruction, FSub(a(0), a(1)));
        case IrOpcode::FPMul32: return Define(instruction, FMul(a(0), a(1)));
        case IrOpcode::FPFma32: return Define(instruction, "aps5_fma(" + a(0) + ", " + a(1) + ", " + a(2) + ")");
        case IrOpcode::FPMad32: return Define(instruction, FAdd(FMul(a(0), a(1)), a(2)));
        case IrOpcode::FPAbs32: return Define(instruction, "abs(" + a(0) + ")");
        case IrOpcode::FPNeg32: return Define(instruction, "(-" + a(0) + ")");
        case IrOpcode::FPMin32: return Define(instruction, FMinMax(instruction, 0, 1, false));
        case IrOpcode::FPMax32: return Define(instruction, FMinMax(instruction, 0, 1, true));
        case IrOpcode::FPMinTri32: return Define(instruction, "aps5_fminmax(aps5_fminmax(" + a(0) + ", " + a(1) + ", false), " + a(2) + ", false)");
        case IrOpcode::FPMaxTri32: return Define(instruction, "aps5_fminmax(aps5_fminmax(" + a(0) + ", " + a(1) + ", true), " + a(2) + ", true)");
        case IrOpcode::FPSaturate32: {
            const auto bits = Unsigned(a(0));
            return Define(instruction, "as_type<float>((" + bits + " - 1u) < 0x7f800000u ? min(" + bits + ", 0x3f800000u) : 0u)");
        }
        case IrOpcode::FPRoundEven32: return Define(instruction, "rint(" + a(0) + ")");
        case IrOpcode::FPFloor32: return Define(instruction, "floor(" + a(0) + ")");
        case IrOpcode::FPCeil32: return Define(instruction, "ceil(" + a(0) + ")");
        case IrOpcode::FPTrunc32: return Define(instruction, "trunc(" + a(0) + ")");
        case IrOpcode::FPFract32: {
            const auto name = Name(instruction);
            Line("const float " + name + "_f = fract(abs(" + a(0) + "));");
            return Define(instruction, "((" + a(0) + " < 0.0f && " + name + "_f != 0.0f) ? " + FSub("1.0f", name + "_f") + " : " + name + "_f)");
        }
        case IrOpcode::LoadBufferU32: return BufferLoad(instruction, 1u);
        case IrOpcode::LoadBufferU32x2: return BufferLoad(instruction, 2u);
        case IrOpcode::LoadBufferU32x3: return BufferLoad(instruction, 3u);
        case IrOpcode::LoadBufferU32x4: return BufferLoad(instruction, 4u);
        case IrOpcode::StoreBufferU32: return BufferStore(instruction, 1u);
        case IrOpcode::StoreBufferU32x2: return BufferStore(instruction, 2u);
        case IrOpcode::StoreBufferU32x3: return BufferStore(instruction, 3u);
        case IrOpcode::StoreBufferU32x4: return BufferStore(instruction, 4u);
        default:
            throw MslNotYet("opcode " + std::string(IrOpcodeName(instruction.Opcode())));
        }
    }

    std::string Definitions() const {
        std::string text;
        for (const auto id : dispatchSpecs) {
            text += "#ifndef " + Spec(id) + "\n#define " + Spec(id) + " 0u\n#endif\n";
        }
        if (!usesSet) return text + "\n";
        std::string slots = "1u";
        for (const auto& [binding, last] : usedBindings) {
            const auto suffix = "0_" + Decimal(binding);
            text += "#ifdef APS5_SLOT_" + suffix + "\n";
            text += "#define APS5_END_" + suffix + " (APS5_SLOT_" + suffix + " + " + Hex(last + 1u) + ")\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (aps5_set0.slot[APS5_SLOT_" + suffix + " + (element)])\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) (aps5_set0.slot[APS5_SIZE_SLOT_0][APS5_SLOT_" + suffix + " + (element)])\n";
            text += "#else\n";
            text += "#define APS5_END_" + suffix + " 0u\n";
            text += "#define APS5_BUFFER_" + suffix + "(element) (static_cast<device uint*>(nullptr))\n";
            text += "#define APS5_BUFFER_BYTES_" + suffix + "(element) 0u\n";
            text += "#endif\n";
            slots = "APS5_MAX(" + slots + ", APS5_END_" + suffix + ")";
        }
        text += "#ifdef APS5_SIZE_SLOT_0\n#define APS5_END_SIZES_0 (APS5_SIZE_SLOT_0 + 1u)\n#else\n#define APS5_END_SIZES_0 0u\n#endif\n";
        text += "#define APS5_MAX(a, b) ((a) > (b) ? (a) : (b))\n";
        text += "struct aps5_set0_slots {\n    device uint* slot [[id(0)]] [APS5_MAX(" + slots + ", APS5_END_SIZES_0)];\n};\n";
        return text + "\n";
    }

    std::string Parameters() const {
        std::vector<std::string> parameters;
        if (usesSet) parameters.push_back("constant aps5_set0_slots& aps5_set0 [[buffer(" + Decimal(RuntimeAbi::DescriptorSet) + ")]]");
        if (usesPush) parameters.push_back("constant uint* aps5_push [[buffer(8)]]");
        if (usesGroup) parameters.push_back("uint3 aps5_group [[threadgroup_position_in_grid]]");
        if (usesLocal) parameters.push_back("uint3 aps5_local [[thread_position_in_threadgroup]]");
        if (usesIndex) parameters.push_back("uint aps5_index [[thread_index_in_threadgroup]]");
        if (usesGlobal) parameters.push_back("uint3 aps5_global [[thread_position_in_grid]]");
        if (usesLane) parameters.push_back("uint aps5_lane [[thread_index_in_simdgroup]]");
        if (usesOrigin) parameters.push_back("uint3 aps5_origin [[grid_origin]]");
        std::string text;
        for (std::size_t index = 0; index < parameters.size(); ++index) {
            if (index != 0) text += ", ";
            text += parameters[index];
        }
        return text;
    }
};

std::uint32_t WordsFor(std::size_t bytes) {
    return static_cast<std::uint32_t>((bytes + sizeof(std::uint32_t) - 1u) / sizeof(std::uint32_t));
}

}

MslProgram EmitMsl(const IrProgram& program, const ShaderStageInputInfo& inputInfo, const CompiledBindingLayout& bindings, const SpirvTargetOptions& target) {
    return Emitter(program, inputInfo, bindings, target).Emit();
}

bool IsMslModuleWords(std::span<const std::uint32_t> words) {
    return !words.empty() && words[0] == MslModuleMagic;
}

std::vector<std::uint32_t> PackMslModuleWords(const MslProgram& program) {
    if (program.entryPoint.empty() || program.entryPoint.size() > 0xffffffffu || program.source.size() > 0xffffffffu) throw std::runtime_error("an MSL module needs an entry point and at most 4 GiB of source");
    const auto entryWords = WordsFor(program.entryPoint.size());
    std::vector<std::uint32_t> words(MslModuleHeaderWords + entryWords + WordsFor(program.source.size()), 0u);
    words[0] = MslModuleMagic;
    words[1] = MslModuleFormat;
    words[3] = program.workgroup[0];
    words[4] = program.workgroup[1];
    words[5] = program.workgroup[2];
    words[6] = static_cast<std::uint32_t>(program.entryPoint.size());
    words[7] = static_cast<std::uint32_t>(program.source.size());
    std::memcpy(words.data() + MslModuleHeaderWords, program.entryPoint.data(), program.entryPoint.size());
    std::memcpy(words.data() + MslModuleHeaderWords + entryWords, program.source.data(), program.source.size());
    return words;
}

MslProgram UnpackMslModuleWords(std::span<const std::uint32_t> words) {
    if (words.size() < MslModuleHeaderWords || words[0] != MslModuleMagic) throw std::runtime_error("the shader module is not an MSL module");
    if (words[1] != MslModuleFormat) throw std::runtime_error("MSL module format " + std::to_string(words[1]) + " is not format " + std::to_string(MslModuleFormat));
    const std::size_t entryBytes = words[6];
    const std::size_t sourceBytes = words[7];
    const auto entryWords = WordsFor(entryBytes);
    if (entryBytes == 0 || words.size() - MslModuleHeaderWords < entryWords || words.size() - MslModuleHeaderWords - entryWords != WordsFor(sourceBytes)) throw std::runtime_error("the MSL module's lengths do not match its " + std::to_string(words.size()) + " words");
    MslProgram program;
    program.workgroup = {words[3], words[4], words[5]};
    program.entryPoint.assign(reinterpret_cast<const char*>(words.data() + MslModuleHeaderWords), entryBytes);
    program.source.assign(reinterpret_cast<const char*>(words.data() + MslModuleHeaderWords + entryWords), sourceBytes);
    return program;
}

std::string MslSpecializationDefine(std::uint32_t id, std::uint32_t value) {
    return "#define " + Spec(id) + " " + Hex(value) + "\n";
}

std::vector<std::uint32_t> SpecializeMslModule(std::span<const std::uint32_t> words, std::span<const PipelineSpecializationConstant> constants) {
    auto program = UnpackMslModuleWords(words);
    std::string defines;
    for (const auto& constant : constants) {
        if (PipelineSpecialization::IsDispatchSupplied(constant.id) || PipelineSpecialization::IsAtomicLockTable(constant.id)) continue;
        defines += MslSpecializationDefine(constant.id, constant.value);
    }
    program.source.insert(0, defines);
    return PackMslModuleWords(program);
}

void NoteMslCoverage(const char* outcome) {
    static std::mutex mutex;
    static std::map<std::string, std::uint64_t> counts;
    std::uint64_t count = 0;
    {
        std::lock_guard lock(mutex);
        count = ++counts[outcome];
    }
    if (std::has_single_bit(count)) std::fprintf(stderr, "[msl-emitter] %s: %llu\n", outcome, static_cast<unsigned long long>(count));
}

}
