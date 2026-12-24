#include <nid/ExportExclusions.hpp>
#include <nid/ElfPatcher.hpp>
#include <nid/MachONidPatcher.hpp>
#include <nid/NidPatcherUtils.hpp>
#include <nid/NativePath.hpp>
#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace Nid {

namespace {

void RequireRange(const std::vector<std::uint8_t>& binary, std::uint64_t offset, std::uint64_t size) {
    if (offset > binary.size() || size > binary.size() - offset) throw std::runtime_error("export reference range out of bounds");
}

template<typename TValue>
TValue ReadValue(const std::vector<std::uint8_t>& binary, std::uint64_t offset) {
    RequireRange(binary, offset, sizeof(TValue));
    TValue value;
    std::memcpy(&value, binary.data() + offset, sizeof(value));
    return value;
}

std::string ReadName(const std::vector<std::uint8_t>& binary, std::uint64_t offset, std::uint64_t size) {
    RequireRange(binary, offset, size);
    if (size == 0) throw std::runtime_error("empty export reference name range");
    const auto start = reinterpret_cast<const char*>(binary.data() + offset);
    const auto end = static_cast<const char*>(std::memchr(start, 0, size));
    if (!end || end == start) throw std::runtime_error("invalid export reference name");
    return {start, end};
}

std::unordered_set<std::string> ReadElfExports(const std::vector<std::uint8_t>& binary) {
    const auto header = ReadValue<Elf64_Ehdr>(binary, 0);
    if (header.e_ident[4] != 2 || header.e_ident[5] != 1 || header.e_shentsize != sizeof(Elf64_Shdr)) throw std::runtime_error("unsupported reference ELF layout");
    RequireRange(binary, header.e_shoff, std::uint64_t{header.e_shnum} * sizeof(Elf64_Shdr));
    std::unordered_set<std::string> result;
    for (std::uint16_t index = 0; index < header.e_shnum; ++index) {
        const auto section = ReadValue<Elf64_Shdr>(binary, header.e_shoff + std::uint64_t{index} * sizeof(Elf64_Shdr));
        if (section.sh_type != kShtDynsym) continue;
        if (section.sh_entsize != sizeof(Elf64_Sym) || section.sh_size % sizeof(Elf64_Sym) || section.sh_link >= header.e_shnum) throw std::runtime_error("invalid reference ELF symbol table");
        RequireRange(binary, section.sh_offset, section.sh_size);
        const auto strings = ReadValue<Elf64_Shdr>(binary, header.e_shoff + std::uint64_t{section.sh_link} * sizeof(Elf64_Shdr));
        if (strings.sh_type != 3) throw std::runtime_error("invalid reference ELF string table");
        RequireRange(binary, strings.sh_offset, strings.sh_size);
        for (std::uint64_t offset = 0; offset < section.sh_size; offset += sizeof(Elf64_Sym)) {
            const auto symbol = ReadValue<Elf64_Sym>(binary, section.sh_offset + offset);
            const auto binding = symbol.st_info >> 4;
            const auto visibility = symbol.st_other & 3;
            if (symbol.st_shndx == kShnUndef || (binding != 1 && binding != 2 && binding != 10) || (visibility != 0 && visibility != 3)) continue;
            if (symbol.st_name >= strings.sh_size) throw std::runtime_error("invalid reference ELF export name");
            result.insert(ReadName(binary, strings.sh_offset + symbol.st_name, strings.sh_size - symbol.st_name));
        }
    }
    if (result.empty()) throw std::runtime_error("reference ELF has no exports");
    return result;
}

std::string ReadText(const std::string& path, std::ifstream& input) {
    std::string text{std::istreambuf_iterator<char>(input), {}};
    if (input.bad()) throw std::runtime_error("cannot read export list: " + path);
    return text;
}

std::string FormatExportList(const std::unordered_set<std::string>& exports) {
    std::vector<std::string> names(exports.begin(), exports.end());
    std::ranges::sort(names);
    std::string text;
    for (const auto& name : names) {
        if (name.find('\n') != std::string::npos) throw std::runtime_error("export name contains a line break: " + name);
        text += name;
        text += '\n';
    }
    return text;
}

}

std::string NormalizeExportName(const std::string& name) {
    if (name.ends_with(Internal::kNidPostfix)) return name.substr(0, name.size() - Internal::kNidPostfixLen);
    return name;
}

std::unordered_set<std::string> ReadExportExclusions(const std::string& path) {
    if constexpr (std::endian::native != std::endian::little) throw std::runtime_error("export references require a little-endian host");
    std::ifstream input(Internal::NativePath(path), std::ios::binary | std::ios::ate);
    if (!input) throw std::runtime_error("cannot open export reference: " + path);
    const auto size = input.tellg();
    if (size <= 0) throw std::runtime_error("empty or unreadable export reference: " + path);
    std::vector<std::uint8_t> binary(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char*>(binary.data()), static_cast<std::streamsize>(binary.size()))) throw std::runtime_error("cannot read export reference: " + path);
    std::unordered_set<std::string> exports;
    if (binary.size() >= 4 && binary[0] == 0x7f && binary[1] == 'E' && binary[2] == 'L' && binary[3] == 'F') {
        exports = ReadElfExports(binary);
    } else if (binary.size() >= 4 && binary[0] == 0xcf && binary[1] == 0xfa && binary[2] == 0xed && binary[3] == 0xfe) {
        // Compared with the C names the patcher sees, so without Mach-O's leading underscore.
        for (const auto& entry : ReadMachOExports(binary)) {
            if (entry.Name.size() < 2 || entry.Name[0] != '_') throw std::runtime_error("invalid reference Mach-O export: " + entry.Name);
            if (!exports.insert(entry.Name.substr(1)).second) throw std::runtime_error("duplicate reference export: " + entry.Name);
        }
        if (exports.empty()) throw std::runtime_error("reference Mach-O has no exports");
    } else {
        throw std::runtime_error("unrecognized export reference format: " + path);
    }
    std::unordered_set<std::string> result;
    result.reserve(exports.size());
    for (const auto& name : exports) {
        auto normalized = NormalizeExportName(name);
        if (normalized.empty()) throw std::runtime_error("empty normalized export reference name");
        result.insert(std::move(normalized));
    }
    return result;
}

std::unordered_set<std::string> ReadExportList(const std::string& path) {
    std::ifstream input(Internal::NativePath(path), std::ios::binary);
    if (!input) throw std::runtime_error("cannot open export list: " + path);
    const auto text = ReadText(path, input);
    if (text.empty() || text.back() != '\n') throw std::runtime_error("malformed export list: " + path);
    std::unordered_set<std::string> result;
    for (std::size_t start = 0; start < text.size();) {
        const auto end = text.find('\n', start);
        if (end == start) throw std::runtime_error("empty name in export list: " + path);
        auto name = text.substr(start, end - start);
        if (!name.empty() && name.back() == '\r') name.pop_back();
        if (name.empty()) throw std::runtime_error("empty name in export list: " + path);
        if (!result.insert(name).second) throw std::runtime_error("duplicate name in export list: " + name);
        start = end + 1;
    }
    return result;
}

bool WriteExportList(const std::string& referencePath, const std::string& path) {
    const auto text = FormatExportList(ReadExportExclusions(referencePath));
    if (std::ifstream existing(Internal::NativePath(path), std::ios::binary); existing && ReadText(path, existing) == text) return false;
    std::ofstream output(Internal::NativePath(path), std::ios::binary | std::ios::trunc);
    if (!output) throw std::runtime_error("cannot write export list: " + path);
    output.write(text.data(), static_cast<std::streamsize>(text.size()));
    output.close();
    if (!output) throw std::runtime_error("cannot write export list: " + path);
    return true;
}

}
