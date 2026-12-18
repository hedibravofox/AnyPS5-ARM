#include "prx/libkernel/include/Api.hpp"
#include "prx/libc/include/general/VabiMacros.hpp"
#include "prx/libc/include/General.hpp"
#include <array>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <pwd.h>
#include <unistd.h>

namespace {
std::optional<std::string> g_loginForTest;

int ReadLogin(char* output, int size) {
    if (g_loginForTest) {
        if (g_loginForTest->empty()) throw std::runtime_error("getlogin_r: host effective user has no account name");
        const std::size_t length = g_loginForTest->size() + 1;
        if (length > static_cast<std::size_t>(size)) return 34;
        std::memcpy(output, g_loginForTest->c_str(), length);
        return 0;
    }
    std::array<char, 16384> storage{};
    passwd entry{};
    passwd* account = nullptr;
    const int error = ::getpwuid_r(::geteuid(), &entry, storage.data(), storage.size(), &account);
    if (error != 0)
        throw std::system_error(error, std::generic_category(), "getlogin_r: getpwuid_r");
    if (account == nullptr || account->pw_name == nullptr || account->pw_name[0] == '\0')
        throw std::runtime_error("getlogin_r: host effective user has no account name");
    const std::size_t length = std::strlen(account->pw_name) + 1;
    if (length > static_cast<std::size_t>(size)) return 34;
    std::memcpy(output, account->pw_name, length);
    return 0;
}
}

extern "C" void LoginNameForTest_nid_no_patch(const char* name) {
    if (name == nullptr) g_loginForTest.reset();
    else g_loginForTest = name;
}

namespace {
constexpr std::size_t MaxLoginName = 33;
std::mutex sessionMutex;
std::optional<std::string> sessionLogin;
}

extern "C" int SetLogin_nid_no_patch(const char* name) {
    if (name == nullptr) return 14;
    const std::size_t length = ::strnlen(name, MaxLoginName);
    if (length == MaxLoginName) return 22;
    std::lock_guard lock(sessionMutex);
    sessionLogin.emplace(name, length);
    return 0;
}

extern "C" int APS5_VABI getlogin_r_nid_postfix(char* output, int size) {
    if (size <= 0) return 34;
    if (output == nullptr) return 14;
    {
        std::lock_guard lock(sessionMutex);
        if (sessionLogin) {
            if (sessionLogin->size() + 1 > static_cast<std::size_t>(size)) return 34;
            const int saved = errno;
            const bool copied = GuestCopyOut_nid_no_patch(output, sessionLogin->c_str(), sessionLogin->size() + 1);
            errno = saved;
            return copied ? 0 : 14;
        }
    }
    char buffer[512]{};
    const int saved = errno;
    const int result = ReadLogin(buffer, static_cast<int>(sizeof(buffer)));
    if (result != 0) {
        errno = saved;
        return result;
    }
    const std::size_t length = std::strlen(buffer) + 1;
    if (length > static_cast<std::size_t>(size)) {
        errno = saved;
        return 34;
    }
    const bool copied = GuestCopyOut_nid_no_patch(output, buffer, length);
    errno = saved;
    return copied ? 0 : 14;
}
