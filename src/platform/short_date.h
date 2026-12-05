#pragma once
// The save slot's date text. Retail 0x703730 breaks the file's write
// time down with localtime and calls GetDateFormatA(0, LOCALE_NOUSEROVERRIDE |
// DATE_SHORTDATE = 0x80000001, &st, NULL, buf, 99): the locale's stock short date with the
// user's overrides ignored. Non-Windows builds keep the C library's "%x".
#include <ctime>
#include <string>

namespace goc::platform {

// "" when the time cannot be broken down (retail keeps the slot's old string then).
std::string short_date(std::time_t t);

}  // namespace goc::platform
