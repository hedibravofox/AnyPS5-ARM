#include "MslSlotUses.hpp"
#include "PipelineSpecialization.hpp"

#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

using namespace ShaderRecompiler;

namespace {

using Values = std::map<std::uint32_t, std::uint32_t>;
using Slots = std::vector<std::uint32_t>;

void Require(bool condition, const std::string& what) {
    if (!condition) throw std::runtime_error(what);
}

void Expect(const std::string& body, const Values& values, const Slots& bindings, const std::string& what, bool push = false, const Slots& uncertain = {}) {
    const auto reached = ReachedMslSlots(CollectMslSlotUses("#include <metal_stdlib>\nfragment float4 main0(constant uint* aps5_push [[buffer(8)]])\n{\n" + body + "\n}\n"), values);
    Require(reached.bindings == bindings, what + ": wrong slots");
    Require(reached.uncertain == uncertain, what + ": wrong uncertain slots");
    Require(reached.readsPushData == push, what + ": wrong push data");
}

void Definitions() {
    const std::string source = "#define APS5_SPEC_7 0x3u\n#ifndef APS5_SPEC_7\n#define APS5_SPEC_7 0x0u\n#endif\n#ifdef APS5_SLOT_0_4\n#define APS5_BUFFER_0_4(element) (aps5_set0.slot[APS5_SLOT_0_4 + (element)])\n#else\n#define APS5_BUFFER_0_4(element) (static_cast<device uint*>(nullptr))\n#endif\nvoid f() { if (APS5_SPEC_7 == 3u) APS5_BUFFER_0_5(0); }\n";
    const auto uses = CollectMslSlotUses(source);
    Require(uses.defaults == Values{{7u, 3u}}, "the first value of a fixed value does not count");
    Require(ReachedMslSlots(uses, {}).bindings == Slots{5u}, "a slot definition counts as a use, or the value in the text is not used");
    Require(ReachedMslSlots(uses, {{7u, 2u}}).bindings.empty(), "a supplied value does not replace the one in the text");
}

void Shapes() {
    const std::string shapes = "switch (APS5_SPEC_1) {\ncase 0x0u: {\nx = APS5_IMAGE_0_10(APS5_SPEC_9).read(y);\nbreak;\n}\ncase 0x3u: {\nx = APS5_IMAGE_0_11(APS5_SPEC_9).read(y);\nbreak;\n}\ndefault: APS5_BUFFER_0_12(0)[0] = 1u; break;\n}";
    Expect(shapes, {{1u, 0u}}, {10u}, "first shape");
    Expect(shapes, {{1u, 3u}}, {11u}, "second shape");
    Expect(shapes, {{1u, 2u}}, {12u}, "no shape");
    Expect("switch (lod) {\ncase 0x0u: if (0x0u < APS5_SPEC_2) APS5_IMAGE_0_1(APS5_SPEC_9).write(a, b); break;\ncase 0x1u: if (0x1u < APS5_SPEC_2) APS5_IMAGE_0_2(APS5_SPEC_9).write(a, b); break;\ndefault: break;\n}", {{2u, 1u}}, {1u}, "mip count");
    Expect("switch (APS5_SPEC_1) {\ncase 0x0u: APS5_BUFFER_0_1(0);\ncase 0x1u: APS5_BUFFER_0_2(0); break;\n}", {{1u, 0u}}, {1u}, "a case that falls through");
    Expect("switch (APS5_SPEC_1) {\ncase 0x0u: APS5_BUFFER_0_1(0);\ncase 0x1u: APS5_BUFFER_0_2(0); break;\n}", {{1u, 1u}}, {}, "a case entered from above", false, {2u});
}

void Branches() {
    const std::string branches = "if (APS5_SPEC_1 != 0u) {\nif (APS5_SPEC_2 == 0x4u) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); }\n} else if (APS5_SPEC_2 == 4u) {\nAPS5_BUFFER_0_3(0);\n} else {\nAPS5_BUFFER_0_4(0);\n}";
    Expect(branches, {{1u, 1u}, {2u, 4u}}, {1u}, "both");
    Expect(branches, {{1u, 1u}, {2u, 5u}}, {2u}, "inner else");
    Expect(branches, {{1u, 0u}, {2u, 4u}}, {3u}, "else if");
    Expect(branches, {{1u, 0u}, {2u, 5u}}, {4u}, "last else");
    Expect("if ((v1 && v2 < APS5_IMAGE_0_3(APS5_SPEC_9).get_array_size())) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); }", {{9u, 0u}}, {1u, 2u, 3u}, "a run-time branch");
    const std::string mixed = "if (v1 && APS5_SPEC_1 != 0u) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); }";
    Expect(mixed, {{1u, 1u}}, {1u, 2u}, "fixed and run-time, on");
    Expect(mixed, {{1u, 0u}}, {2u}, "fixed and run-time, off");
    for (const auto& [test, below, equal, above] : std::vector<std::tuple<std::string, bool, bool, bool>>{{"APS5_SPEC_1 < 4u", true, false, false}, {"APS5_SPEC_1 <= 4u", true, true, false}, {"APS5_SPEC_1 > 4u", false, false, true}, {"APS5_SPEC_1 >= 4u", false, true, true}, {"4u < APS5_SPEC_1", false, false, true}, {"4u >= APS5_SPEC_1", true, true, false}}) {
        for (const auto& [value, on] : std::vector<std::pair<std::uint32_t, bool>>{{3u, below}, {4u, equal}, {5u, above}}) Expect("if (" + test + ") APS5_BUFFER_0_1(0);", {{1u, value}}, on ? Slots{1u} : Slots{}, test);
    }
}

void Choices() {
    const std::string remap = "z = APS5_SPEC_1 != 0u ? z * as_type<float>(aps5_push[0x1au]) : f(APS5_BUFFER_0_2(0), 1u);";
    Expect(remap, {{1u, 1u}}, {}, "push data on the chosen side", true);
    Expect(remap, {{1u, 0u}}, {2u}, "push data on the other side of a choice", true);
    Expect("if (APS5_SPEC_1 != 0u) { z = as_type<float>(aps5_push[0x1au]); }", {{1u, 0u}}, {}, "push data in a dropped branch");
    Expect("z = g(a, APS5_SPEC_1 == 1u ? APS5_BUFFER_0_1(0) : APS5_SPEC_1 == 2u ? APS5_BUFFER_0_2(0) : APS5_BUFFER_0_3(0), APS5_BUFFER_0_4(0));", {{1u, 2u}}, {2u, 4u}, "nested choice");
}

void TargetMerges() {
    const auto uses = CollectMslSlotUses("#ifdef APS5_SLOT_0_103\n#define APS5_END_0_103 (APS5_SLOT_0_103 + 1u)\n#endif\n#define APS5_MERGE_SLOT_0 (APS5_SLOT_0_104 + APS5_SPEC_21248)\n");
    Require(ReachedMslSlots(uses, {{21248u, 0u}}).bindings == Slots{104u}, "the target of a color target merge is not a use, or a slot's own definition is one");
}

void DisabledStore() {
    const std::string store = "if (v1 && APS5_SPEC_1 != 0u) { APS5_BUFFER_0_0(0); }";
    Expect(store, {{1u, 0u}}, {}, "a formatted store through a disabled buffer");
    Expect(store, {{1u, 0x16facu}}, {0u}, "a formatted store through a buffer");
}

void Masks() {
    const std::string access = "if (v1 && (APS5_SPEC_1 & 0x7f000u) != 0u) { APS5_BUFFER_0_0(0); }";
    Expect(access, {{1u, 0u}}, {}, "a raw access through a disabled buffer");
    Expect(access, {{1u, 0x30000fffu}}, {}, "a raw access through a buffer without a format");
    Expect(access, {{1u, 0x16facu}}, {0u}, "a raw access through a buffer");
    const std::string sides = "if ((APS5_SPEC_1 & 1u) == 0u) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); }";
    Expect(sides, {{1u, 2u}}, {1u}, "a masked fixed value without its bit");
    Expect(sides, {{1u, 3u}}, {2u}, "a masked fixed value with its bit");
}

void NoLanes() {
    Expect("if (false) { APS5_IMAGE_0_38(0); } else { APS5_BUFFER_0_1(0); }", {}, {1u}, "an access without a lane");
    Expect("if ((false && APS5_SPEC_1 != 0u)) { APS5_BUFFER_0_0(0); }\nAPS5_BUFFER_0_2(0);", {{1u, 1u}}, {2u}, "a store without a lane");
    Expect("if (false || v1) { APS5_BUFFER_0_0(0); }\nz = false ? APS5_BUFFER_0_3(0) : APS5_BUFFER_0_4(0);", {}, {0u, 4u}, "a condition with one false side");
}

void Uncertain() {
    Expect("if ((APS5_SPEC_1 + 1u) != 0u) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); }", {{1u, 1u}}, {}, "a computed fixed value", false, {1u, 2u});
    Expect("if (APS5_SPEC_1 == 1u || v1) { APS5_BUFFER_0_1(0); }\nAPS5_BUFFER_0_2(0);", {{1u, 1u}}, {2u}, "an either-or with a fixed value", false, {1u});
    Expect("if (APS5_SPEC_1 == 1u) { APS5_BUFFER_0_1(0); }", {}, {}, "a fixed value nobody supplies", false, {1u});
    Expect("if ((APS5_SPEC_1 + 1u) != 0u) { APS5_BUFFER_0_1(0); }\nAPS5_BUFFER_0_1(0);", {{1u, 0u}}, {1u}, "a slot that is also read for certain");
}

void SuppliedLater() {
    const auto pages = std::to_string(PipelineSpecialization::StorePages);
    const auto source = "#define APS5_SPEC_" + pages + " 0x0u\nvoid f() { if (APS5_SPEC_" + pages + " != 0u) { APS5_BUFFER_0_1(0); } else { APS5_BUFFER_0_2(0); } }";
    Require(ReachedMslSlots(CollectMslSlotUses(source), {}).bindings == Slots{1u, 2u}, "a value that only the dispatch supplies decides about a slot");
}

void Compared() {
    const auto reached = ReachedMslSlots(CollectMslSlotUses("void f() { APS5_BUFFER_0_1(0); APS5_BUFFER_0_5(0); APS5_BUFFER_0_61(0); if ((APS5_SPEC_1 + 1u) != 0u) { APS5_BUFFER_0_7(0); } }"), {{1u, 0u}});
    const auto difference = CompareMslSlots(reached, Slots{0u, 1u}, true);
    Require(difference == MslSlotDifference{{0u}, {5u}, {61u}, {7u}, true} && !difference.Equal(), "a missing, an extra and an uncertain slot are not told apart");
    const auto unused = CompareMslSlots({{1u, 61u, 62u}, {}, true}, Slots{1u}, true);
    Require(unused.Equal() && unused.unusedShaderData == Slots{61u, 62u}, "unused shader data counts as a difference");
    const auto pixel = CompareMslSlots({{66u, 126u, 127u}, {}, true}, Slots{66u}, true);
    Require(pixel.Equal() && pixel.unusedShaderData == Slots{126u, 127u}, "unused shader data of a pixel program counts as a difference");
    const auto tables = CompareMslSlots({{260u, 261u}, {}, false}, Slots{}, false);
    Require(tables.extra == Slots{260u, 261u}, "an extra image table counts as shader data");
    Require(!CompareMslSlots({{1u}, {}, false}, Slots{1u, 61u}, false).Equal(), "missing shader data does not count as a difference");
    Require(!CompareMslSlots({{1u}, {}, false}, Slots{1u}, true).Equal(), "missing push data does not count as a difference");
}

void Broken() {
    bool threw = false;
    try {
        static_cast<void>(CollectMslSlotUses("void f() { if (a) { }"));
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Require(threw, "a text with an open bracket is read");
}

}

int main() {
    try {
        Definitions();
        Shapes();
        Branches();
        Choices();
        TargetMerges();
        DisabledStore();
        Masks();
        NoLanes();
        Uncertain();
        SuppliedLater();
        Compared();
        Broken();
        std::puts("MSL slot use tests passed");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
