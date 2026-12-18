void exit(int code);
static int Add(int value) { return value + 3; }
static int Twice(int value) { return value * 2; }
struct [[gnu::packed]] Table {
    char tag;
    int (*first)(int);
    char gap[3];
    int (*second)(int);
    const char* text;
};
struct Table aps5UnalignedTable = {'t', Add, {1, 2, 3}, Twice, "pq"};
void _start(void* block) {
    (void)block;
    exit(aps5UnalignedTable.second(aps5UnalignedTable.first(4)) + aps5UnalignedTable.text[1] - 'p' + aps5UnalignedTable.tag - 't');
}
