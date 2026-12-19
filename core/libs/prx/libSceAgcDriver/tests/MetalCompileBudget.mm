#include "prx/libSceAgcDriver/Execution/include/MetalCompileBudget.hpp"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

int Failures = 0;

void Expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "metal compile budget: %s\n", what);
    ++Failures;
}

NSError* Failure(NSString* text) {
    return [NSError errorWithDomain:@"MTLLibraryErrorDomain" code:3 userInfo:@{NSLocalizedDescriptionKey: text}];
}

int MostAtOnce(AgcDriver::Metal::CompileBudget& budget, std::size_t bytes) {
    std::atomic<int> inside{0};
    std::atomic<int> most{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; ++i) {
        threads.emplace_back([&] {
            NSError* error = nil;
            AgcDriver::Metal::BuildWithRetry(budget, bytes, error, [&]() -> id {
                const int now = ++inside;
                int seen = most.load();
                while (now > seen && !most.compare_exchange_weak(seen, now)) {}
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                --inside;
                return @"built";
            });
        });
    }
    for (auto& thread : threads) thread.join();
    return most.load();
}

}

int main() {
    @autoreleasepool {
        using namespace AgcDriver::Metal;
        CompileBudget budget;
        {
            NSError* error = nil;
            int calls = 0;
            std::size_t held = 0;
            id result = BuildWithRetry(budget, 9'000'000, error, [&]() -> id {
                if (++calls == 1) {
                    error = Failure(@"Compiler encountered XPC_ERROR_CONNECTION_INTERRUPTED");
                    return nil;
                }
                held = budget.bytes;
                return @"built";
            });
            Expect(result != nil && calls == 2, "a failure that names no source line was not retried once");
            Expect(held == CompileBytesAtOnce, "the retry did not hold the whole budget");
            Expect(budget.bytes == 0, "the budget was not freed after a retry");
        }
        {
            NSError* error = nil;
            int calls = 0;
            id result = BuildWithRetry(budget, 9'000'000, error, [&]() -> id {
                ++calls;
                error = Failure(@"program_source:12:3: error: use of undeclared identifier");
                return nil;
            });
            Expect(result == nil && calls == 1 && error != nil, "a source error was retried or lost its error");
        }
        {
            NSError* error = nil;
            int calls = 0;
            id result = BuildWithRetry(budget, 9'000'000, error, [&]() -> id {
                ++calls;
                error = Failure(@"Compiler encountered XPC_ERROR_CONNECTION_INTERRUPTED");
                return nil;
            });
            Expect(result == nil && calls == 2 && error != nil && budget.bytes == 0, "a repeating failure did not stop after its second try with its error");
        }
        Expect(MostAtOnce(budget, 6'000'000) == 1, "two 6 MB compiles ran together");
        const int medium = MostAtOnce(budget, 3'000'000);
        Expect(medium >= 2 && medium <= 3, "3 MB compiles did not run two or three at a time");
        Expect(MostAtOnce(budget, 100'000) >= 4, "small compiles were held back");
        Expect(budget.bytes == 0, "the budget was not freed at the end");
        if (Failures == 0) std::puts("metal compile budget: passed");
        return Failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
}
