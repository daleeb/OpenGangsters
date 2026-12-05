// Illegal-business display names, index = CellPremises::ill_type (the section-1 part-B type
// order). Shared by the game's cell panel (game::illegal_name) and the 0x60C590 telegram
// composer's building arm (World::cell_vt_name).
#pragma once

namespace goc::core {

inline const char* illegal_business_name(int t) {
    static const char* const kNames[15] = {
        "Card Game", "Casino", "Counterfeit Press", "Dice Game",
        "Gambling Den", "Grifters", "Insider Trading", "Loan Shark",
        "Moonshine Still", "Numbers Racket", "Office", "Prizefight Ring",
        "Speakeasy", "Teamsters", "Whorehouse"};
    return (t >= 0 && t < 15) ? kNames[t] : "Business";
}

}  // namespace goc::core
