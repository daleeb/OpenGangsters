#include "game/mixer_keys.h"

namespace goc::game {

MixerKeys read_mixer_keys(Settings& settings) {
    if (!settings.has("MIXER_SFX_VOLUME")) {
        settings.set_int("MIXER_SFX_VOLUME", 200);
        settings.set_int("MIXER_CD_VOLUME", 100);
        settings.set_int("MIXER_SFX_MUTE", 0);
        settings.set_int("MIXER_CD_MUTE", 0);
    }
    int last = 0;
    const auto rd = [&](const char* key) {
        last = settings.get_int(key, last);
        return last & 0xFF;
    };
    MixerKeys k;
    k.sfx_vol = rd("MIXER_SFX_VOLUME");
    k.cd_vol = rd("MIXER_CD_VOLUME");
    k.sfx_mute = rd("MIXER_SFX_MUTE") != 0;
    k.cd_mute = rd("MIXER_CD_MUTE") != 0;
    return k;
}

void persist_mixer_keys(Settings& settings, const MixerKeys& k) {
    settings.set_int("MIXER_SFX_VOLUME", k.sfx_vol);
    settings.set_int("MIXER_CD_VOLUME", k.cd_vol);
    settings.set_int("MIXER_SFX_MUTE", k.sfx_mute ? 1 : 0);
    settings.set_int("MIXER_CD_MUTE", k.cd_mute ? 1 : 0);
}

}  // namespace goc::game
