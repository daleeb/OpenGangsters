# Mods for New Custom Game

For players. The original keeps its prices, profits, crimes, weapons and people in tables, and many players changed
the game by editing them. A custom game can use such tables. Your copy of the original is never touched, and no other
game sees a mod.

## Make one

1. Main menu, **New Custom Game**, **Mod Files**, **New Mod**. This makes a folder, `My Mod`, with the original's
   tables as text files.
2. **Open Folder** shows it. Change the numbers with any text editor, and delete the tables you did not change.
3. Press **Use** beside the mod and start the game.

Mods for the original work too: put the edited files, `.txt` or `.xtx`, into a folder of their own beside `My Mod`.
They may also be in a folder `Data` inside it.

The mods are in `%APPDATA%\OpenGangsters\mods` on Windows, in `~/.local/share/OpenGangsters/mods` on Linux and in
`~/Library/Application Support/OpenGangsters/mods` on macOS.

## What the tables hold

| File | What it sets |
|---|---|
| `Constants` | How many citizens, policemen and F.B.I. agents, what a gang starts with, how afraid and how hostile people are, bribes, the election, court cases |
| `crime` | For each crime: how long it takes, how many men, suspicion, sentence, risk |
| `economics` | The 171 legal businesses: how many, profit, running costs, price, protection, police guards |
| `illegal economics` | The same for the rackets |
| `Income Groups`, `RunningCosts` | What the profit and cost groups named in both economics tables stand for |
| `Illegal Profit`, `Market Share` | How profit falls when there are more of a kind |
| `Business Suspicion` | How suspicious a racket is behind each kind of front |
| `Empty Land Cost`, `Land Value Reductions` | The price of land, and how much crimes take off it |
| `Hit Table`, `Damage Table`, `CART` | Guns, and fights with fists and knives |
| `Character Generation`, `Hoods` | The skills of recruits, and the forty men with a name of their own |
| `Street.hor`, `Street.ver` | The streets' names |
| `Names.dat` | People's names. **New Mod** leaves it out, because it is packed |

Lines that start with `#` are notes. Keep the number of rows and columns. The page checks every table and says which
one has a mistake, so a broken mod does not start a broken game.

## Good to know

- The settings on the other tabs apply on top of the mod. While one is unchanged, the mod's own number counts.
- The original's ready-made maps have their own land prices, profits and streets. There a mod changes the rest.
- The game keeps the mod's tables in its saves. You can delete the folder and still load them.
- In multiplayer the host's mod goes to every player by itself.
- To share a mod, share its folder, for example on [our Discord server](https://discord.gg/YncaKDpaSv).
