#include "guest_signals.hpp"

struct Context;

struct Exception {
    uint64_t type;
    void (*cleanup)(int, Exception*);
    uint64_t first, second;
};

struct ProcedureInfo {
    uint64_t start, end, lsda, handler, gp, flags;
    uint32_t format, unwindInfoSize;
    uint64_t unwindInfo, extra;
};

extern "C" {
int _Unwind_Backtrace(int (*trace)(Context*, void*), void* argument);
int _Unwind_ForcedUnwind(Exception* exception, int (*stop)(int, int, uint64_t, Exception*, Context*, void*), void* argument);
uint64_t _Unwind_GetRegionStart(Context* context);
uint64_t _Unwind_GetLanguageSpecificData(Context* context);
uint64_t _Unwind_GetIP(Context* context);
uint64_t _Unwind_FindEnclosingFunction(void* address);
int strcmp(const char* left, const char* right);
void qsort(void* base, size_t count, size_t width, int (*compare)(const void*, const void*));
int LandByCursor();
extern const char LandByCursorPad[];
int Probe(int (*trace)(Context*, void*), void* argument);
int ProbeCaller(int (*trace)(Context*, void*), void* argument);
}

constexpr int NoReason = 0, NormalStop = 4;
constexpr uint64_t ForeignType = 0x54455354464f5200;

template<class Function>
static Function Slot(Context* context, int index) {
    return reinterpret_cast<Function>((*reinterpret_cast<void***>(context))[index]);
}

static bool ValidRegister(Context* context, int number) { return Slot<bool (*)(Context*, int)>(context, 2)(context, number); }
static uint64_t GetRegister(Context* context, int number) { return Slot<uint64_t (*)(Context*, int)>(context, 3)(context, number); }
static void SetRegister(Context* context, int number, uint64_t value) { Slot<void (*)(Context*, int, uint64_t)>(context, 4)(context, number, value); }
static int Step(Context* context) { return Slot<int (*)(Context*, bool)>(context, 8)(context, false); }
static void JumpTo(Context* context) { Slot<void (*)(Context*)>(context, 10)(context); }
static void SetInfo(Context* context, bool returnAddress) { Slot<void (*)(Context*, bool)>(context, 13)(context, returnAddress); }
static const char* RegisterName(Context* context, int number) { return Slot<const char* (*)(Context*, int)>(context, 14)(context, number); }

static ProcedureInfo Info(Context* context) {
    ProcedureInfo info;
    __builtin_memset(&info, 0xa5, sizeof(info));
    Slot<void (*)(Context*, ProcedureInfo*)>(context, 9)(context, &info);
    return info;
}

template<class Function>
static uint64_t EntryOf(Function function) {
    return reinterpret_cast<uint64_t>(function);
}

extern "C" [[gnu::noinline]] int Probe(int (*trace)(Context*, void*), void* argument) {
    const int result = _Unwind_Backtrace(trace, argument);
    asm volatile("" : : : "memory");
    return result;
}

extern "C" [[gnu::noinline]] int ProbeCaller(int (*trace)(Context*, void*), void* argument) {
    const int result = Probe(trace, argument);
    asm volatile("" : : : "memory");
    return result;
}

#if defined(REJECT)

static int Reject(Context* context, void*) {
    if (REJECT == 0) GetRegister(context, 17);
    if (REJECT == 1) SetRegister(context, 17, 0);
    if (REJECT == 2) Slot<double (*)(Context*, int)>(context, 6)(context, 17);
    if (REJECT == 3) Slot<void (*)(Context*, int, double)>(context, 7)(context, 17, 1.0);
    return NormalStop;
}

extern "C" [[noreturn]] void _start(void*) {
    ProbeCaller(Reject, nullptr);
    exit(0);
}

#else

static void CheckRegisters(Context* context) {
    for (int number = -2; number <= 16; ++number) Require(ValidRegister(context, number));
    Require(!ValidRegister(context, -3) && !ValidRegister(context, 17));
    Require(GetRegister(context, -1) == GetRegister(context, 16) && GetRegister(context, -1) == _Unwind_GetIP(context));
    Require(GetRegister(context, -2) == GetRegister(context, 7));
    const auto rbx = GetRegister(context, 3);
    SetRegister(context, 3, rbx ^ 1);
    Require(GetRegister(context, 3) == (rbx ^ 1));
    SetRegister(context, 3, rbx);
    Require(!Slot<bool (*)(Context*, int)>(context, 5)(context, 17));
    Require(!Slot<bool (*)(Context*)>(context, 11)(context));
}

static void CheckRegisterNames(Context* context) {
    const struct { int number; const char* name; } expected[] = {
        {-1, "rip"}, {-2, "rsp"}, {0, "rax"}, {3, "rbx"}, {7, "rsp"}, {15, "r15"}, {16, "rip"}, {17, "xmm0"}, {32, "xmm15"},
        {33, "unknown register"}, {-3, "unknown register"}};
    for (const auto& entry : expected) Require(strcmp(RegisterName(context, entry.number), entry.name) == 0);
}

static void CheckInfo(Context* context, uint64_t function) {
    const auto ip = GetRegister(context, -1);
    const auto info = Info(context);
    Require(info.start == function && info.start < ip && ip < info.end);
    Require(info.unwindInfo != 0 && info.format == 0x04000000 && info.flags == 0);
    uint32_t length;
    memcpy(&length, reinterpret_cast<const void*>(info.unwindInfo), sizeof(length));
    Require(info.unwindInfoSize == length + 4);
    Require(info.extra != 0 && info.extra <= info.start);
    Require(info.start == _Unwind_GetRegionStart(context) && info.lsda == _Unwind_GetLanguageSpecificData(context));
}

static int CheckCursor(Context* context, void* argument) {
    ++*static_cast<int*>(argument);
    const auto probe = EntryOf(&Probe), caller = EntryOf(&ProbeCaller);
    const auto ip = GetRegister(context, -1), rsp = GetRegister(context, -2);
    CheckInfo(context, probe);
    CheckRegisters(context);
    CheckRegisterNames(context);

    SetRegister(context, -1, caller);
    SetInfo(context, false);
    Require(Info(context).start == caller);
    SetRegister(context, -1, 0);
    SetInfo(context, false);
    const auto missing = Info(context);
    const ProcedureInfo none = {};
    Require(memcmp(&missing, &none, sizeof(none)) == 0);
    Require(Step(context) == 0 && GetRegister(context, -1) == 0);
    SetRegister(context, -1, ip);
    SetInfo(context, true);
    CheckInfo(context, probe);

    Slot<void (*)(Context*)>(context, 0)(context);
    Slot<void (*)(Context*)>(context, 1)(context);
    Require(GetRegister(context, -1) == ip && Info(context).start == probe);

    Require(Step(context) == 1);
    CheckInfo(context, caller);
    Require(GetRegister(context, -2) > rsp);
    int frames = 1, result;
    while ((result = Step(context)) == 1 && frames < 4096) ++frames;
    Require(result == 0 && frames >= 2);
    return NormalStop;
}

struct Walk {
    bool cursor;
    int probes, compares, sorts;
};

static int Compare(const void* left, const void* right);
extern "C" int SortFrom(Walk* walk);

static void Count(Context* context, Walk& walk) {
    const auto start = _Unwind_GetRegionStart(context);
    walk.probes += start == EntryOf(&ProbeCaller);
    walk.compares += start == EntryOf(&Compare);
    walk.sorts += start == EntryOf(&SortFrom);
}

static int WalkFrames(Context* context, void* argument) {
    auto& walk = *static_cast<Walk*>(argument);
    Count(context, walk);
    if (!walk.cursor) return NoReason;
    while (Step(context) == 1) Count(context, walk);
    return NormalStop;
}

static Walk* sorting = nullptr;

[[gnu::noinline]] static int Compare(const void* left, const void* right) {
    if (Walk* walk = sorting) {
        sorting = nullptr;
        ProbeCaller(WalkFrames, walk);
    }
    return *static_cast<const int*>(left) - *static_cast<const int*>(right);
}

extern "C" [[gnu::noinline]] int SortFrom(Walk* walk) {
    int values[] = {3, 1, 2};
    sorting = walk;
    qsort(values, 3, sizeof(values[0]), Compare);
    return values[0] * 100 + values[1] * 10 + values[2];
}

static void CheckWalkThroughHostFrames() {
    for (int cursor = 0; cursor < 2; ++cursor) {
        Walk walk = {cursor == 1, 0, 0, 0};
        Require(SortFrom(&walk) == 123);
        Require(walk.probes == 1 && walk.compares == 1);
        Require(walk.sorts == 1);
    }
}

asm(".text\n"
    "    .globl LandByCursor\n"
    "    .globl LandByCursorPad\n"
    "    .type LandByCursor, @function\n"
    "LandByCursor:\n"
    "    .cfi_startproc\n"
    "    .cfi_personality 155, DW.ref.__gxx_personality_v0\n"
    "    .cfi_lsda 27, .Lexceptions\n"
    "    pushq %rbx\n"
    "    .cfi_def_cfa_offset 16\n"
    "    .cfi_offset %rbx, -16\n"
    "    movl $1000, %ebx\n"
    ".Lcall:\n"
    "    callq JumpFromDeeper\n"
    ".Lreturned:\n"
    "    movl $-1, %eax\n"
    "    popq %rbx\n"
    "    .cfi_def_cfa_offset 8\n"
    "    retq\n"
    "    .cfi_def_cfa_offset 16\n"
    "LandByCursorPad:\n"
    "    addl %ebx, %eax\n"
    "    addl %edx, %eax\n"
    "    popq %rbx\n"
    "    .cfi_def_cfa_offset 8\n"
    "    retq\n"
    "    .cfi_endproc\n"
    "    .size LandByCursor, .-LandByCursor\n"
    "    .section .gcc_except_table,\"a\",@progbits\n"
    ".Lexceptions:\n"
    "    .byte 255\n"
    "    .byte 255\n"
    "    .byte 1\n"
    "    .uleb128 .LsitesEnd-.Lsites\n"
    ".Lsites:\n"
    "    .uleb128 .Lcall-LandByCursor\n"
    "    .uleb128 .Lreturned-.Lcall\n"
    "    .uleb128 LandByCursorPad-LandByCursor\n"
    "    .uleb128 0\n"
    ".LsitesEnd:\n"
    "    .text\n");

static int JumpToLanding(Context* context, void*) {
    while (_Unwind_GetRegionStart(context) != EntryOf(&LandByCursor)) Require(Step(context) == 1);
    SetRegister(context, 0, 200);
    SetRegister(context, 1, 30);
    SetRegister(context, -1, EntryOf(LandByCursorPad));
    JumpTo(context);
    return NormalStop;
}

static int cleanups = 0;
struct Guard { ~Guard() { ++cleanups; } };

extern "C" [[gnu::used, gnu::noinline]] void JumpFromDeeper() {
    Guard guard;
    uint64_t kept;
    asm volatile("movl $7, %%ebx\n movq %%rbx, %0" : "=r"(kept) : : "rbx");
    ProbeCaller(JumpToLanding, &kept);
    asm volatile("" : : : "rbx", "memory");
}

static struct {
    int count, version, actions;
    uint64_t type, region;
    Exception* exception;
    void* argument;
} stopped;

static int Stop(int version, int actions, uint64_t type, Exception* exception, Context* context, void* argument) {
    ++stopped.count;
    stopped.version = version;
    stopped.actions = actions;
    stopped.type = type;
    stopped.exception = exception;
    stopped.argument = argument;
    stopped.region = _Unwind_GetRegionStart(context);
    return NormalStop;
}

extern "C" [[gnu::noinline]] void ForceUnwindFromHere() {
    int argument = 0;
    Exception exception = {ForeignType, nullptr, 0, 0};
    _Unwind_ForcedUnwind(&exception, Stop, &argument);
    Require(stopped.count == 1 && stopped.version == 1);
    Require(stopped.actions == (2 | 8));
    Require(stopped.type == ForeignType && stopped.exception == &exception && stopped.argument == &argument);
    Require(stopped.region == EntryOf(&ForceUnwindFromHere));
}

static int StopAtOnce(Context* context, void* argument) {
    *static_cast<uint64_t*>(argument) += _Unwind_GetRegionStart(context);
    return NormalStop;
}

static int dataMarker = 7;

extern "C" [[gnu::noinline]] void* AddressInsideCaller() {
    return __builtin_return_address(0);
}

extern "C" [[gnu::noinline]] void* EnclosingFromInside() {
    void* inside = AddressInsideCaller();
    Require(_Unwind_FindEnclosingFunction(inside) == EntryOf(&EnclosingFromInside));
    return inside;
}

extern "C" [[gnu::noinline]] void* EnclosingFromOtherInside() {
    void* inside = AddressInsideCaller();
    Require(_Unwind_FindEnclosingFunction(inside) == EntryOf(&EnclosingFromOtherInside));
    return inside;
}

static void CheckEnclosing() {
    Require(_Unwind_FindEnclosingFunction(EnclosingFromInside()) == EntryOf(&EnclosingFromInside));
    Require(_Unwind_FindEnclosingFunction(EnclosingFromOtherInside()) == EntryOf(&EnclosingFromOtherInside));
    Require(_Unwind_FindEnclosingFunction(nullptr) == 0);
    Require(_Unwind_FindEnclosingFunction(&dataMarker) == 0);
}

static void CheckAll() {
    int calls = 0;
    Require(ProbeCaller(CheckCursor, &calls) == NormalStop && calls == 1);
    uint64_t region = 0;
    Require(Probe(StopAtOnce, &region) == NormalStop && region == EntryOf(&Probe));
    CheckWalkThroughHostFrames();
    for (int round = 0; round < 100; ++round) Require(LandByCursor() == 1230);
    Require(cleanups == 0);
    stopped = {};
    ForceUnwindFromHere();
    CheckEnclosing();
}

extern "C" [[noreturn]] void _start(void*) {
    CheckAll();
    OnOtherThread(CheckAll);
    exit(0);
}

#endif
