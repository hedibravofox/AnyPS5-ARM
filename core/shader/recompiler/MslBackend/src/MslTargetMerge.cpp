#include "MslBackend/MslTargetMerge.hpp"
#include "EmitterSupport/BufferFormatInfo.hpp"
#include "PipelineSpecialization.hpp"

#include <array>
#include <bit>
#include <cstdio>
#include <stdexcept>

namespace ShaderRecompiler {

namespace {

constexpr std::string_view Prelude = R"MSL(
static inline float aps5_blend_add(float a, float b)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return a + b;
}

static inline float aps5_blend_sub(float a, float b)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return a - b;
}

static inline float aps5_blend_mul(float a, float b)
{
#pragma metal fp math_mode(safe)
#pragma metal fp contract(off)
    return a * b;
}

static inline float aps5_small_float(uint word, uint offset, uint bits)
{
    return float(as_type<half>(ushort(extract_bits(word, offset, bits) << (15u - bits))));
}
)MSL";

std::string Hex(std::uint32_t value) {
    std::array<char, 16> text{};
    std::snprintf(text.data(), text.size(), "0x%xu", static_cast<unsigned>(value));
    return text.data();
}

std::string Float(std::uint32_t bits) {
    return "as_type<float>(" + Hex(bits) + ")";
}

std::string Add(const std::string& a, const std::string& b) { return "aps5_blend_add(" + a + ", " + b + ")"; }
std::string Sub(const std::string& a, const std::string& b) { return "aps5_blend_sub(" + a + ", " + b + ")"; }
std::string Mul(const std::string& a, const std::string& b) { return "aps5_blend_mul(" + a + ", " + b + ")"; }
std::string Min(const std::string& a, const std::string& b) { return "precise::fmin(" + a + ", " + b + ")"; }
std::string Max(const std::string& a, const std::string& b) { return "precise::fmax(" + a + ", " + b + ")"; }

std::string PackedFactor(std::uint32_t factor, const std::string& source, const std::string& destination, const std::string& alpha) {
    switch (factor) {
    case 0u: return "0.0f";
    case 1u: return "1.0f";
    case 2u: return source;
    case 3u: return Sub("1.0f", source);
    case 4u: return alpha;
    case 5u: return Sub("1.0f", alpha);
    case 6u: return "1.0f";
    case 7u: return "0.0f";
    case 8u: return destination;
    case 9u: return Sub("1.0f", destination);
    case 10u: return Min(alpha, "0.0f");
    default: throw std::runtime_error("MSL emitter: a blended packed color target has an unsupported blend factor");
    }
}

std::string PackedTerm(std::uint32_t factor, const std::string& value, const std::string& weight) {
    return factor == 0u ? "0.0f" : factor == 1u ? value : Mul(value, weight);
}

std::string Factor(const TargetBlend& blend, std::uint32_t kind, std::uint32_t channel, const std::string& source, const std::string& destination) {
    const bool alpha = channel == 3u;
    const auto of = [&](const std::string& vector, std::uint32_t component) { return vector + "." + "xyzw"[component]; };
    switch (kind) {
    case 0u: return "0.0f";
    case 1u: return "1.0f";
    case 2u: return of(source, channel);
    case 3u: return Sub("1.0f", of(source, channel));
    case 4u: return of(destination, channel);
    case 5u: return Sub("1.0f", of(destination, channel));
    case 6u: return of(source, 3u);
    case 7u: return Sub("1.0f", of(source, 3u));
    case 8u: return of(destination, 3u);
    case 9u: return Sub("1.0f", of(destination, 3u));
    case 10u: return Float(blend.constants[channel]);
    case 11u: return Sub("1.0f", Float(blend.constants[channel]));
    case 12u: return Float(blend.constants[3]);
    case 13u: return Sub("1.0f", Float(blend.constants[3]));
    case 14u: return alpha ? "1.0f" : Min(of(source, 3u), Sub("1.0f", of(destination, 3u)));
    default: throw std::runtime_error("MSL emitter: a color target blend names an unsupported blend factor");
    }
}

std::string Equation(std::uint32_t operation, const std::string& source, const std::string& sourceFactor, const std::string& destination, const std::string& destinationFactor) {
    switch (operation) {
    case 0u: return Add(Mul(source, sourceFactor), Mul(destination, destinationFactor));
    case 1u: return Sub(Mul(source, sourceFactor), Mul(destination, destinationFactor));
    case 2u: return Sub(Mul(destination, destinationFactor), Mul(source, sourceFactor));
    case 3u: return Min(source, destination);
    case 4u: return Max(source, destination);
    default: throw std::runtime_error("MSL emitter: a color target blend names an unsupported blend operation");
    }
}

std::string Name(std::size_t entry) {
    return "aps5_merge" + std::to_string(entry);
}

std::string Coordinates(const TargetMerge& merge) {
    const std::string pixel = "uint2(aps5_position.xy)";
    return merge.layered ? pixel + ", min(aps5_layer + APS5_SPEC_" + std::to_string(PipelineSpecialization::MeshLayerBase) + " + " + Hex(merge.firstSlice) + ", " + Hex(merge.lastSlice) + ")" : pixel;
}

std::string Read(const TargetMerge& merge, std::size_t entry) {
    return "aps5_merges.t" + std::to_string(entry) + ".read(" + Coordinates(merge) + ")";
}

std::string PackedColor(const TargetMerge& merge, std::size_t entry, const std::string& color) {
    if (merge.blendControl == 0u) return "const float4 " + Name(entry) + "_color = " + color + ";";
    if (merge.packing != ColorExportPacking::Float11_11_10) throw std::runtime_error("MSL emitter: a blending color target merge into a target other than 11_11_10 float");
    const auto info = GetFormatInfo(IrBufferFormat::Format10_11_11Float);
    const auto sourceFactor = merge.blendControl & 0x1fu;
    const auto combine = (merge.blendControl >> 5u) & 7u;
    const auto destinationFactor = (merge.blendControl >> 8u) & 0x1fu;
    const auto alpha = color + ".w";
    std::string text;
    std::array<std::string, 4> components;
    for (std::uint32_t component = 0; component < components.size(); ++component) {
        const auto source = color + "." + "xyzw"[component];
        if (component >= info.componentCount) {
            components[component] = source;
            continue;
        }
        const auto destination = Name(entry) + "_d" + std::to_string(component);
        text += "const float " + destination + " = aps5_small_float(" + Name(entry) + "_stored, " + std::to_string(info.componentBitOffset[component]) + "u, " + std::to_string(info.componentBits[component]) + "u); ";
        const auto sourceTerm = PackedTerm(sourceFactor, source, PackedFactor(sourceFactor, source, destination, alpha));
        const auto destinationTerm = PackedTerm(destinationFactor, destination, PackedFactor(destinationFactor, source, destination, alpha));
        switch (combine) {
        case 0u: components[component] = Add(sourceTerm, destinationTerm); break;
        case 1u: components[component] = Sub(sourceTerm, destinationTerm); break;
        case 2u: components[component] = Min(source, destination); break;
        case 3u: components[component] = Max(source, destination); break;
        case 4u: components[component] = Sub(destinationTerm, sourceTerm); break;
        default: throw std::runtime_error("MSL emitter: a blended packed color target has an unsupported combine function");
        }
    }
    return text + "const float4 " + Name(entry) + "_color = float4(" + components[0] + ", " + components[1] + ", " + components[2] + ", " + components[3] + ");";
}

}

std::string_view MslTargetMergePrelude() {
    return Prelude;
}

void CheckMslTargetMerges(const ShaderPixelInputInfo& pixel, bool writesDepth, bool writesStencil, bool writesGuestMemory, bool pixelInterlock) {
    const auto& first = pixel.merges.front();
    const std::string name = first.blend.enabled ? "blending into an unclamped normalized color target" : first.blendControl != 0u ? "blending into an 11_11_10 float color target" : "a partial write of a packed color target";
    if (writesDepth || writesStencil || pixel.psDepthExportEnable || pixel.psSampleMaskExportEnable || pixel.psStencilRefExportEnable || pixel.psAlphaToCoverage || pixel.QuadMasked() || (pixel.psPixelKillEnable && !pixel.psEarlyZ && pixel.mergeDepthStencilWrites)) {
        throw std::runtime_error(name + " merges inside the pixel shader after early depth and stencil tests, which a shader that kills pixels under late tests of a draw writing depth or stencil, exports depth, stencil or coverage, or runs with a quad sample mask cannot use");
    }
    if (!pixel.psEarlyZ && pixel.mergeDepthStencilTests && writesGuestMemory) {
        throw std::runtime_error(name + " merges inside the pixel shader after early depth and stencil tests, which a shader that writes guest memory (stores, atomics or GDS) under late tests cannot use: the pixels the tests reject would still write it");
    }
    if (!pixelInterlock) throw std::runtime_error(name + " needs the fragmentShaderPixelInterlock feature, which the device lacks");
}

std::string MslMergeArguments(const std::vector<MslMergeTexture>& textures) {
    std::string text = "#if APS5_MSL_DEPTH16\n#error a color target merge needs early depth tests, which a depth rounded in the pixel function rules out\n#endif\n";
    std::string members;
    std::string next;
    for (std::size_t entry = 0; entry < textures.size(); ++entry) {
        const auto slot = "APS5_MERGE_SLOT_" + std::to_string(entry);
        const auto start = next.empty() ? std::string("0u") : next;
        text += "#define " + slot + " (" + textures[entry].slot + ")\n";
        if (!next.empty()) text += "#if " + slot + " < " + start + "\n#error the color target merges are not in slot order\n#endif\n";
        members += "#if " + slot + " > " + start + "\n    device uint* pad" + std::to_string(entry) + " [[id(" + start + ")]] [" + slot + " - " + start + "];\n#endif\n";
        members += "    " + textures[entry].type + " t" + std::to_string(entry) + " [[id(" + slot + "), raster_order_group(0)]];\n";
        next = "(" + slot + " + 1u)";
    }
    return text + "struct aps5_merge_slots {\n" + members + "};\n";
}

std::string MslMergeDeclarations(const ShaderPixelInputInfo& pixel) {
    std::string text;
    for (std::size_t entry = 0; entry < pixel.merges.size(); ++entry) {
        text += "    " + std::string(pixel.merges[entry].blend.enabled ? "float4 " : "uint ") + Name(entry) + " = 0;\n    bool " + Name(entry) + "_pending = false;\n";
    }
    return text;
}

std::string MslMergeExport(const TargetMerge& merge, std::size_t entry, const std::string& color, const std::string& packed) {
    const auto name = Name(entry);
    if (!merge.blend.enabled) {
        return "const uint " + name + "_stored = " + Read(merge, entry) + ".x; " + PackedColor(merge, entry, color) + " " + name + " = (" + name + "_stored & " + Hex(~merge.mask) + ") | ((" + packed + ") & " + Hex(merge.mask) + "); " + name + "_pending = true;";
    }
    const auto stored = name + "_stored";
    const auto& blend = merge.blend;
    std::array<std::string, 4> result;
    for (std::uint32_t channel = 0; channel < result.size(); ++channel) {
        const bool alpha = channel == 3u;
        const auto source = color + "." + "xyzw"[channel];
        const auto destination = stored + "." + "xyzw"[channel];
        const auto value = Equation(alpha ? blend.alphaOperation : blend.colorOperation, source, Factor(blend, alpha ? blend.alphaSource : blend.colorSource, channel, color, stored), destination, Factor(blend, alpha ? blend.alphaDestination : blend.colorDestination, channel, color, stored));
        result[channel] = ((blend.writeMask >> channel) & 1u) != 0u ? Min(Max(value, blend.snorm ? "-1.0f" : "0.0f"), "1.0f") : destination;
    }
    return "const float4 " + stored + " = " + Read(merge, entry) + "; " + name + " = float4(" + result[0] + ", " + result[1] + ", " + result[2] + ", " + result[3] + "); " + name + "_pending = true;";
}

std::string MslMergeFlush(const ShaderPixelInputInfo& pixel, bool validMask) {
    std::string text;
    for (std::size_t entry = 0; entry < pixel.merges.size(); ++entry) {
        const auto& merge = pixel.merges[entry];
        const auto name = Name(entry);
        text += "if (" + name + "_pending" + (validMask ? " && aps5_valid != 0u" : "") + ") aps5_merges.t" + std::to_string(entry) + ".write(" + (merge.blend.enabled ? name : "uint4(" + name + ", 0u, 0u, 0u)") + ", " + Coordinates(merge) + "); ";
    }
    return text;
}

}
