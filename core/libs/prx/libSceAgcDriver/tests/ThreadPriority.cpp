#include "prx/libSceAgcDriver/Execution/include/ThreadPriority.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

using namespace AgcDriver;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void ParseTests() {
    for (const char* text : {static_cast<const char*>(nullptr), "", "off"}) Require(ParseThreadPriorityMode(text) == ThreadPriorityMode::Off, std::string("APS5_THREAD_PRIORITY=") + (text == nullptr ? "(unset)" : text) + " must leave priorities alone");
    Require(ParseThreadPriorityMode("rt") == ThreadPriorityMode::Realtime, "APS5_THREAD_PRIORITY=rt must ask for real-time priority");
    Require(ParseThreadPriorityMode("high") == ThreadPriorityMode::High, "APS5_THREAD_PRIORITY=high must ask for a nice level");
    for (const char* text : {"hgih", "HIGH", "realtime", "on", "1", "0", " high"}) {
        bool threw = false;
        try {
            static_cast<void>(ParseThreadPriorityMode(text));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        Require(threw, std::string("APS5_THREAD_PRIORITY=") + text + " must be rejected");
    }
}

}

int main() {
    try {
        ParseTests();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
