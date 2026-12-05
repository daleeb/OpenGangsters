// The MIXER_* registry group, read and written the way retail does (0x4BB6C0 at App_Init,
// 0x4BB7A0 from the minimize handler). The mixer itself stays the recode's in-process one (OS
// mixer lines cannot be reproduced cross-platform: the open residual).
#pragma once

#include "game/settings.h"

namespace goc::game {

// The four values as the setters see them: volumes 0..255, mutes 0 / 1 (low byte, the setters
// are __fastcall(unsigned __int8)).
struct MixerKeys {
    int sfx_vol = 200;
    int cd_vol = 100;
    bool sfx_mute = false;
    bool cd_mute = false;
};

// 0x4BB6C0: if MIXER_SFX_VOLUME is absent write 200 / 100 / 0 / 0 (@0x4BB6D2-@0x4BB71D); then read
// SFX volume, CD volume, SFX mute, CD mute through ONE buffer that is never reset
// (@0x4BB722-@0x4BB791): an absent or non-DWORD key keeps the previous key's value. The low byte
// of each is applied.
MixerKeys read_mixer_keys(Settings& settings);

// 0x4BB7A0 (L25 of 0x72DD90, reached only from WM_SIZE SIZE_MINIMIZED @0x69F3D9-@0x69F400): write the
// four keys in that order. Exit (WM_DESTROY) writes nothing.
void persist_mixer_keys(Settings& settings, const MixerKeys& k);

}  // namespace goc::game
