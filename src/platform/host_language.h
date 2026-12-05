#pragma once
// The host's language switch. Retail 0x729EF0 (@0x72A0A8-@0x72A0C1) stores
// `GetSystemDefaultLangID() & 0x3FF` in dword_902860 once at start; 7 = LANG_GERMAN. Its only
// readers are 0x5DC080 (a person set on fire dies at once on a German system) and 0x72BA90 (the
// people sprite bank, PeopleSprites4 / 2 instead of 3 / 1).
// Non-Windows builds (no retail counterpart): false.

namespace goc::platform {

bool host_is_german();

}  // namespace goc::platform
