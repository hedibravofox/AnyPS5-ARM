int snprintf(char* buffer, unsigned long size, const char* format, ...);
int sprintf(char* buffer, const char* format, ...);
int printf(const char* format, ...);
int puts(const char* text);
void exit(int code);

void _start(void* block) {
    (void)block;
    char buffer[512];
    char other[256];
    snprintf(buffer, sizeof buffer, "[%d|%s|%5.2f|%llx|%c|%u|%e|%-6s|%+d|%g|%d|%d|%d|%f]", -42, "guest", 3.14159, 0x123456789abcdefull, 'Z', 4000000000u,
             12345.678, "ab", 7, 0.000123, 1, 2, 3, 2.5);
    puts(buffer);
    sprintf(other, "%s/%08.3f/%x/%ld", "tail", -1.5, 255u, -9876543210l);
    puts(other);
    printf("printf %d %s %.1f %d %d %d %d %d %d %.2f\n", 9, "args", 1.25, 1, 2, 3, 4, 5, 6, 9.75);
    exit(0);
}

#ifdef MAIN_WRAPPER
int main(void) {
    _start(0);
    return 0;
}
#endif
