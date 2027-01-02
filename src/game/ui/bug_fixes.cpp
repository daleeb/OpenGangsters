#include "game/ui/bug_fixes.h"

namespace goc::game::ui {

namespace {

constexpr BugFix kRivals[] = {
    {1, "A rival gang that has too many plain pistols pays for better guns, but always gets rifles.",
     "It gets the guns it paid for."},
    {17, "When a rival gang picks too big an area for a job, such as extorting or recruiting, it drops the job.",
     "It makes the area smaller and does the job."},
    {20, "A rival gang that wants to fix a trial never reaches a juror.",
     "It bribes, threatens or kills the juror who hates it most."},
    {36, "Rival gangs give their best guns to their worst shots, and to the men with the safest jobs.",
     "The best shots and the men with the most dangerous jobs get them."},
};

constexpr BugFix kStreet[] = {
    {71, "Hoods and crew leaders who are beaten up get to their feet and carry on with their job as if nothing "
         "had happened.",
     "They drop the job and walk home. For the rest of the week they only follow orders you give them in the "
     "street."},
    {2, "A bomb or Molotov thrown in the street only hurts people on the exact square it lands on, not "
        "someone right beside it on the next square.",
     "It hurts everyone close by."},
    {51, "Men who flee, on your Flee button or on their own, run towards headquarters or in any direction, "
         "sometimes straight at the danger.",
     "In the open, they run away from the police and rivals near them."},
    {49, "Half of all hoods never look around for enemies while they stand still.",
     "They all do."},
    {4, "A crew leader who sees a killing and then spots a policeman reacts to the body, not to the "
        "policeman.",
     "He reacts to the policeman."},
    {3, "A gang that loses a building forgets everything it knew about it.",
     "It keeps what it found out."},
};

constexpr BugFix kKidnap[] = {
    {14, "If a kidnapping is cut short, the victim can stand frozen for the rest of the game.",
     "He is let go."},
    {28, "A hood without a lieutenant never fights back when he is kidnapped, and walks home soon after.",
     "He can fight off kidnappers who have no guns. If he loses, he becomes a prisoner."},
    {29, "Kidnapping a hood who belongs to no gang crashed the 1998 game. With the switch off he is just "
         "left standing.",
     "The kidnapping goes ahead."},
    {8, "If a man grabs his victim while his own crew is still meeting in the street, the meeting is "
        "cancelled and the crew loses its orders for the week.",
     "The meeting goes on."},
    {26, "A lieutenant held prisoner walks home at the end of the week, but the prisoner list still shows "
         "him.",
     "He stays a prisoner."},
    {52, "A lieutenant who is still held when nobody guards him any more is sometimes never set free.",
     "He is always set free."},
    {12, "A kidnapped gang boss never shows up among the prisoners.",
     "He is listed like anyone else."},
};

constexpr BugFix kPolice[] = {
    {73, "Your lawyer can't bribe the policemen who investigate your crimes. His list leaves them out.",
     "They are on his list. An investigator who takes the money drops the case."},
    {72, "With Hostility switched on, City Hall and the police headquarters always have the same colour on the "
         "map.",
     "The colour shows what the mayor and the police chief think of you."},
    {11, "Police who arrest a gang boss make him stop, but don't take him with them.",
     "They take him in."},
    {74, "When police investigate a crime, a witness who is ready to talk is struck off, and the case falls "
         "apart. Hardly anyone you see arrested is ever put on trial.",
     "A witness who is ready to talk stays. Only one who is afraid of the gang drops out, so cases reach the "
     "court."},
    {75, "A witness your men threaten stays a witness. Only a bribe gets him out of the case.",
     "He drops out of the case, as he does for a bribe."},
    {76, "When a trial can't be held because no juror is left, everyone accused of the crime goes to prison.",
     "They go free."},
    {77, "Of several men convicted together, every second one is never taken away. One who was still at large stays on the street for good.",
     "All of them are taken away."},
    {78, "A gangster held for two crimes walks free as soon as one of the cases is dropped or ends in an acquittal. His other trial then ends too, because nobody is in the cell.",
     "He stays in the cell while another trial or a solved case waits for him."},
    {35, "A police squad goes out to investigate a crime once at most, then waits at the station.",
     "Each new week it gets another chance to go out."},
    {10, "A policeman picking his next target can overlook a gangster who has no lieutenant, even in plain "
         "sight.",
     "He can go after him too."},
    {9, "A policeman with four gangsters in sight loses track of all of them.",
     "He can keep track of four."},
    {63, "Where two gangs do business in the same part of the city, the policemen on the beat there are sent "
         "away every week.",
     "They stay on the beat."},
};

constexpr BugFix kOrders[] = {
    {39, "Orders you give a lieutenant during his crew's street meeting are lost when the meeting ends.",
     "He carries them out."},
    {55, "A Go To order with Wait on sends the man about 15 squares somewhere else.",
     "He goes where you pointed. Wait has no effect on Go To."},
    {37, "If a crew is split up on its way to a street meeting, some men can walk to the map's top left "
         "corner and stay there.",
     "They meet where their new leader is."},
    {48, "When a crew loses men during the week, a job that moves to another man can be written over one the "
         "crew is already doing.",
     "Each job gets its own place."},
    {64, "When you plan a week, a long job for several men can be put on top of hours one of them already "
         "spends on another job, so a crew looks less busy than it is.",
     "Every job gets hours of its own."},
    {65, "When a crew has no time for a bombing, it still takes the dynamite for it from the store.",
     "The dynamite stays in the store."},
    {79, "With more than one base, a crew can say it needs more people although it has enough: the newest job "
         "alone decides which base everybody starts from.",
     "Every base is tried before a job is turned down."},
};

constexpr BugFix kGangs[] = {
    {60, "A man who has died or been arrested can still be hired.",
     "He can't."},
    {23, "A lieutenant convicted while he is still free goes to jail, and a copy of him turns up for hire.",
     "There is only one of him, in jail."},
    {31, "When a gang's first lieutenant is killed as a prisoner, his men drop off its lists and miss that "
         "week's pay. A player's gang never gets them back.",
     "They go back to the gang at once."},
    {25, "When a rival gang's crew leader loses his rank at the week's end, his men can vanish from that "
         "gang's lists. This is rare.",
     "They go back to the gang."},
    {62, "A lieutenant who runs a building and is in police hands at the week's end loses the post, but the "
         "building still counts him as its manager.",
     "The post is free."},
    {24, "When a new mayor is elected, other officials are marked as having already run, and never stand "
         "again.",
     "They can still stand."},
    {42, "Dead gang members stay on the clipboard's gang lists until the week ends.",
     "They are taken off."},
    {21, "Some prisoners you kill stay on their gang's lists until the week ends.",
     "They are taken off at once."},
};

constexpr BugFix kCars[] = {
    {56, "Two men can get into the same car, and one ends up where the other was going.",
     "One driver per car, and the other man walks."},
    {57, "Lawyers, police squads and men exporting goods can also get into a car someone else is driving.",
     "They leave it alone."},
    {34, "Each load of goods not delivered by the week's end costs the city a van for good.",
     "The van goes back to work."},
    {41, "A man who has exported goods keeps the city's van until next week.",
     "He gives it back, and walks until the next week."},
    {44, "A lieutenant who is arrested and later let out can keep the police car that took him in.",
     "He doesn't."},
};

constexpr BugFix kCity[] = {
    {43, "When a mixed block of shops is built, the game mixes up how well each business suits the area.",
     "Each business is judged by how well it really suits the area."},
    {33, "Small shops on some shopping blocks nearly always get an attic if their design has one.",
     "It's a coin toss."},
    {61, "A man who can't find a way to where he is going can jump sideways.",
     "He takes another way, if there is one."},
    {38, "A man being recruited doesn't face the man who is talking to him.",
     "He does."},
};

constexpr BugFix kScreens[] = {
    {58, "A long briefing in Options pushes the OK button off the screen.",
     "The window fits, and the text scrolls. Use Up, Down, Page Up and Page Down."},
    {53, "The Owned list in the map legend jumps back to its first line when the number of businesses you "
         "run changes.",
     "It keeps the line you had picked."},
    {54, "In short Set Up lists, the Down key moves the highlight past the last entry.",
     "It stops at the last entry."},
    {18, "On the Personnel page, the lit tab and the cards sometimes don't match. This is rare.",
     "They always match."},
    {13, "On the gang page, the empty space for a man's picture can be dragged as if someone was in it.",
     "It does nothing."},
    {66, "A man can hold 200 of each weapon or vehicle, but the shop's Accept button goes on selling to him.",
     "It stops at 200."},
    {67, "A manager's new pay is forgotten if you press the trading or repair button right after setting it.",
     "It is kept."},
    {68, "The search box of the map's business lists misses some names, and everything typed in small "
         "letters.",
     "It finds them."},
    {69, "In the game your boss wears other clothes than on the menu page where you choose the face, often "
         "with a hat on top.",
     "The boss keeps the clothes from the menu, also in the newspaper and the Hall of Fame."},
    {70, "Four of the faces you can choose have another hair colour in the menu than in the game.",
     "The menu shows the hair colour of the game."},
};

constexpr BugFix kSmall[] = {
    {16, "With no free parking space, a car is left wherever the search ended, even inside a building.",
     "It isn't put there."},
    {46, "In rare cases a lieutenant who was arrested can use an F.B.I. car until the week ends.",
     "He can't."},
    {59, "Very rarely, a man who takes over another man's walk to a car ends up slightly beside its door.",
     "He gets to the door."},
    {15, "A city with almost no buildings still gets one car, which never happens in a normal city.",
     "It gets none."},
    {50, "People going to a warehouse without a door walk to the next block's corner. No normal city has such "
         "a warehouse.",
     "They go to the warehouse."},
};

constexpr BugGroup kGroups[] = {
    {"Rival Gangs", kRivals},
    {"On the Street", kStreet},
    {"Kidnapping and Prisoners", kKidnap},
    {"Police", kPolice},
    {"Orders and Crews", kOrders},
    {"Gang Members and Elections", kGangs},
    {"Cars and Vans", kCars},
    {"The City and Its People", kCity},
    {"Screens and Lists", kScreens},
    {"Small Things You Will Hardly Notice", kSmall},
};

}  // namespace

std::span<const BugGroup> bug_groups() { return kGroups; }

int bug_fix_count() {
    int n = 0;
    for (const BugGroup& g : kGroups) n += static_cast<int>(g.fixes.size());
    return n;
}

std::string bug_fixes_markdown() {
    std::string s =
        "# What \"Fix original bugs\" changes\n\n"
        "The original game has bugs that OpenGangsters copies faithfully. The **Fix original bugs** switch "
        "corrects " + std::to_string(bug_fix_count()) + " of them. It is off by default.\n\n"
        "- Turn it on before you start a game: **New Game**, **Game Options**, **Advanced Options**, or on "
        "the **New Custom Game** screen.\n"
        "- It counts for new games. A saved game keeps the setting it was started with.\n"
        "- The same list is in the game, on the button beside the switch.\n";
    for (const BugGroup& g : kGroups) {
        s += "\n## " + std::string(g.title) + "\n\n| In the original | With the switch on |\n|---|---|\n";
        for (const BugFix& f : g.fixes) s += "| " + std::string(f.was) + " | " + f.now + " |\n";
    }
    return s;
}

}  // namespace goc::game::ui
