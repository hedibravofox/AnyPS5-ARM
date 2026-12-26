int ProgramTwice(int value);
extern int ProgramNumbers[3];
int ModuleSum(int value);
int ModuleStore(int value);
int (*ModuleCallback(void))(int);

#if defined(MODULE)

static int* const lastNumber = &ProgramNumbers[2];
static int (*const callback)(int) = ProgramTwice;

int ModuleSum(int value) {
    int sum = ProgramTwice(value) + *lastNumber;
    for (int i = 0; i < 3; ++i) sum += ProgramTwice(ProgramNumbers[i]);
    return sum;
}

int ModuleStore(int value) {
    ProgramNumbers[1] = value;
    return ProgramNumbers[0] + ProgramNumbers[1];
}

int (*ModuleCallback(void))(int) {
    return callback;
}

#else

void exit(int code);

int ProgramNumbers[3] = {10, 20, 30};
static int calls;

int ProgramTwice(int value) {
    ++calls;
    return 2 * value;
}

static int Run(void) {
    if (ModuleSum(1) != 152) return 1;
    if (calls != 4) return 2;
    if (ModuleStore(5) != 15 || ProgramNumbers[1] != 5) return 3;
    if (ModuleCallback() != ProgramTwice) return 4;
    return ModuleCallback()(21) == 42 && calls == 5 ? 0 : 5;
}

void _start(void* block) {
    (void)block;
    exit(Run());
}

#endif
