#include "prx/libSceImeDialog/include/Api.hpp"
#include "prx/libc/include/GuestArena.hpp"
#include "SceTypes.hpp"
#include "prx/libSceIme/include/ImeInput.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <cstring>

namespace {

void ClobberErrno(std::uintptr_t, std::size_t) { errno = 99; }

constexpr int StatusNone = 0;
constexpr int StatusRunning = 1;
constexpr int StatusFinished = 2;
constexpr std::uint32_t EndStatusOk = 0;
constexpr std::uint32_t EndStatusAborted = 2;
constexpr int ErrorInvalidAddress = static_cast<int>(0x80bc0031u);
constexpr int ErrorInvalidInputTextBuffer = static_cast<int>(0x80bc0017u);
constexpr int ErrorNotOpened = static_cast<int>(0x80bc0002u);

void Require(bool value, const char* message) {
    if (value) return;
    std::fprintf(stderr, "%s\n", message);
    std::abort();
}

}

int main() {
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(ClobberErrno);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(ClobberErrno);
    for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
        const auto* badParam = reinterpret_cast<const Param*>(address);
        errno = 71;
        Require(sceImeDialogInit(badParam, nullptr) == ErrorInvalidAddress, "an unmapped param returns ErrorInvalidAddress");
        Require(errno == 71, "unmapped param check preserves errno");
        Require(sceImeDialogGetStatus() == StatusNone, "a rejected param leaves no dialog open");
    }
    const Param valid{};
    for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
        const auto* badExtended = reinterpret_cast<const ExtendedParam*>(address);
        errno = 71;
        Require(sceImeDialogInit(&valid, badExtended) == ErrorInvalidAddress, "an unmapped extended param returns ErrorInvalidAddress");
        Require(errno == 71, "unmapped extended param check preserves errno");
        Require(sceImeDialogGetStatus() == StatusNone, "a rejected extended param leaves no dialog open");
    }
    for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
        Param unmappedText{};
        unmappedText.max_text_length = 8;
        unmappedText.input_text_buffer = reinterpret_cast<char16_t*>(address);
        errno = 71;
        Require(sceImeDialogInit(&unmappedText, nullptr) == ErrorInvalidInputTextBuffer, "an unmapped input text buffer returns ErrorInvalidInputTextBuffer");
        Require(errno == 71, "unmapped input text buffer check preserves errno");
        Require(sceImeDialogGetStatus() == StatusNone, "an unreadable input text buffer leaves no dialog open");
    }
    {
        char16_t text[8]{};
        Param param{};
        param.max_text_length = 8;
        param.input_text_buffer = text;
        Require(sceImeDialogInit(&param, nullptr) == 0, "a writable buffer opens the dialog");
        for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
            errno = 71;
            Require(sceImeDialogGetCurrentStarState(static_cast<std::int64_t>(address)) == ErrorInvalidAddress, "an unmapped star state pointer returns ErrorInvalidAddress");
            Require(errno == 71, "unmapped star state check preserves errno");
        }
        std::uint32_t star = 0xa5a5a5a5u;
        errno = 71;
        Require(sceImeDialogGetCurrentStarState(static_cast<std::int64_t>(reinterpret_cast<std::uintptr_t>(&star))) == 0, "a writable star state pointer succeeds");
        Require(errno == 71, "writing the star state preserves errno");
        Require(star == 0, "the star state is written as 0");
        Require(sceImeDialogTerm() == 0, "the star state dialog closes");
    }
    Require(sceImeDialogGetPanelPositionAndForm(nullptr) == ErrorNotOpened, "a closed dialog rejects a null position and form pointer with ErrorNotOpened");
    for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
        auto* badForm = reinterpret_cast<PositionAndForm*>(address);
        Require(sceImeDialogGetPanelPositionAndForm(badForm) == ErrorNotOpened, "a closed dialog rejects an unmapped position and form pointer with ErrorNotOpened");
    }
    PositionAndForm closedForm{};
    closedForm.width = 0xdeadbeefu;
    closedForm.height = 0xcafebabeu;
    Require(sceImeDialogGetPanelPositionAndForm(&closedForm) == ErrorNotOpened, "a closed dialog rejects a valid position and form pointer with ErrorNotOpened");
    Require(closedForm.width == 0xdeadbeefu && closedForm.height == 0xcafebabeu, "a closed dialog leaves the position and form output untouched");
    std::uint32_t width = 0xdeadbeef;
    std::uint32_t height = 0xdeadbeef;
    Require(sceImeDialogGetPanelSize(nullptr, nullptr, nullptr) == ErrorInvalidAddress, "null panel size pointers return ErrorInvalidAddress");
    for (const std::uintptr_t address : {std::uintptr_t{1}, ~std::uintptr_t{0xfff}}) {
        auto* badWidth = reinterpret_cast<uint32_t*>(address);
        errno = 71;
        Require(sceImeDialogGetPanelSize(nullptr, badWidth, &height) == ErrorInvalidAddress, "an unmapped panel width pointer returns ErrorInvalidAddress");
        Require(errno == 71, "unmapped panel width check preserves errno");
        auto* badHeight = reinterpret_cast<uint32_t*>(address);
        errno = 71;
        Require(sceImeDialogGetPanelSize(nullptr, &width, badHeight) == ErrorInvalidAddress, "an unmapped panel height pointer returns ErrorInvalidAddress");
        Require(errno == 71, "unmapped panel height check preserves errno");
    }
    Require(width == 0xdeadbeef && height == 0xdeadbeef, "a failed size query leaves both outputs untouched");
    Require(sceImeDialogGetPanelSize(nullptr, &width, &height) == 0, "valid panel size pointers succeed");
    Require(width == 1920 && height == 1080, "panel size dimensions match defaults");
    GuestArena::GuestArenaSetHostReadHook_nid_no_patch(nullptr);
    GuestArena::GuestArenaSetHostWriteHook_nid_no_patch(nullptr);
    return 0;
}
