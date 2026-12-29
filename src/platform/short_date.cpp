#include "platform/short_date.h"

#include <chrono>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace goc::platform {

std::time_t file_time_to_time_t(std::filesystem::file_time_type t) {
#if defined(_LIBCPP_VERSION)
    // libc++'s file clock counts from 1970, as system_clock does.
    return static_cast<std::time_t>(
        std::chrono::floor<std::chrono::seconds>(t.time_since_epoch()).count());
#elif defined(_WIN32)
    // FILETIME ticks count from 1601. clock_cast needs icu.dll's leap second table, which Windows 10
    // has only since version 1903; it throws without it (B126).
    constexpr long long kUnixEpoch = 11644473600LL;   // 1601-01-01 to 1970-01-01, in seconds
    return static_cast<std::time_t>(
        std::chrono::floor<std::chrono::seconds>(t.time_since_epoch()).count() - kUnixEpoch);
#else
    return std::chrono::system_clock::to_time_t(
        std::chrono::clock_cast<std::chrono::system_clock>(t));
#endif
}

std::string short_date(std::time_t t) {
    std::tm tmv{};
#if defined(_WIN32)
    if (localtime_s(&tmv, &t) != 0) return std::string();
    // 0x703730: {year + 1900, mon + 1, wday, mday, hour, min, sec, ms 0}.
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(tmv.tm_year + 1900);
    st.wMonth = static_cast<WORD>(tmv.tm_mon + 1);
    st.wDayOfWeek = static_cast<WORD>(tmv.tm_wday);
    st.wDay = static_cast<WORD>(tmv.tm_mday);
    st.wHour = static_cast<WORD>(tmv.tm_hour);
    st.wMinute = static_cast<WORD>(tmv.tm_min);
    st.wSecond = static_cast<WORD>(tmv.tm_sec);
    st.wMilliseconds = 0;
    char buf[100] = {};
    // Locale 0 (LOCALE_NEUTRAL), flags 0x80000001 = LOCALE_NOUSEROVERRIDE | DATE_SHORTDATE.
    if (GetDateFormatA(0, LOCALE_NOUSEROVERRIDE | DATE_SHORTDATE, &st, nullptr, buf, 99) == 0)
        return std::string();
    return buf;
#else
    if (localtime_r(&t, &tmv) == nullptr) return std::string();
    char buf[32];
    if (std::strftime(buf, sizeof(buf), "%x", &tmv) == 0) return std::string();
    return buf;
#endif
}

}  // namespace goc::platform
