# Reticulayer: Player guide

Everything you need to install, use and remove Reticulayer. No technical knowledge needed; if you can copy files into
a folder, you can install it.

- [Installing](#installing)
- [Checking that it works](#checking-that-it-works)
- [Settings](#settings)
- [Updating to a new version](#updating-to-a-new-version)
- [Other mods](#other-mods)
- [Uninstalling](#uninstalling)
- [When something goes wrong](#when-something-goes-wrong)
- [Questions and answers](#questions-and-answers)

## Installing

### 1. Back up your saved games

Reticulayer is beta software, and the game saves some of what it draws (lot pictures, Sim portraits) into your saved
games. Make a copy first, so that you can always go back.

**Windows:** open File Explorer, paste `%USERPROFILE%\Saved Games\Electronic Arts` into the address bar and press
Enter. Copy the folder `The Sims 25` somewhere safe, for example to your desktop or a USB stick.

**Linux (Proton):** the saved games are inside Steam's folder for the game, at
`steamapps/compatdata/3314060/pfx/drive_c/users/steamuser/Saved Games/Electronic Arts/The Sims 25` in your Steam
library. Copy the `The Sims 25` folder somewhere safe.

To go back to the backup later: close the game, delete the `The Sims 25` folder and put your copy in its place.

### 2. Download Reticulayer

Go to the [Releases](https://github.com/lotharsm/reticulayer/releases) page, download the zip of the newest release
(`reticulayer-<version>.zip`) and unzip it.

### 3. Find the game folder

**Steam:** right-click **The Sims Legacy Collection** in your library and choose **Manage > Browse local files**. The
folder that opens holds `Sims.exe`: this is the game folder.

**EA app:** the game folder is `C:\Program Files\EA Games\The Sims Legacy`, unless you chose another folder when
installing the game. Windows asks for permission when you copy files there; that is expected.

### 4. Copy the files

Copy these files from the zip into the game folder, next to `Sims.exe`:

- `msvfw32.dll`
- `reticulayer.dll`
- `reticulayer.ini` (the settings; optional, everything is on without it)

**Linux (Proton) only:** also copy `reticulayer-wine.dll`, then tell Proton to use Reticulayer's files: in Steam,
right-click the game, choose **Properties > General**, and type this into **Launch options**:

    WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%

### 5. Play

Start the game from Steam or the EA app as usual. There is nothing else to start: Reticulayer switches itself on
for The Sims and leaves every other program alone.

## Checking that it works

- **Look:** the game should look smooth and sharp, with crisp text. Press **Ctrl+F11** in the game to switch
  Reticulayer's picture improvements off, and again to switch them back on. The difference is easiest to see when you
  zoom in fully.
- **Read the log:** after the first start, the game folder has a new folder `reticulayer` (if the game is installed
  under `C:\Program Files`, look in `%LOCALAPPDATA%\Reticulayer` instead). Open `reticulayer.log` in
  it with a text editor and look near the end for a line that starts with `Reticulayer` and ends with
  `filter override ON (Ctrl+F11 toggles)`. If it says `all 33 game shaders recognised`, everything works.

## Settings

Everything is switched on out of the box, and most players never need to change anything. To change a setting, open
`reticulayer.ini` in the game folder with a text editor (Notepad is fine). Every setting there starts with `;`, which
means it is not used. To change one, delete the `;` at the start of its line and set it to `0` (off) or `1` (on). Save
the file; the change takes effect the next time you start the game.

| Setting | What `0` does |
|---|---|
| `enabled` | Reticulayer's picture improvements start switched off; Ctrl+F11 still switches them on. The sharper small panels (clock, needs) stay off until the next start. The last three settings are not affected. |
| `ui_redraw` | The buttons and frames of the live-mode control panel and the buttons of the neighborhood screens are enlarged from the game's pictures like the rest of the interface, instead of being drawn anew. |
| `res_1080_15x` | At the game's 1920x1080 setting, the interface stays at the game's smallest size instead of 1.5 times as large. |
| `native_res` | On the first start (no resolution saved yet), the game starts at 1024x768 instead of your screen's resolution. |
| `fast_sprites` | The game prepares its pictures with its own, slower code again, so zooming pauses a little longer. |

The last three are the only places where Reticulayer changes how the game itself runs (in memory, never on disk).
Turn one off if you suspect it of a problem, or if a game update stops it from working.

## Updating to a new version

Close the game, download the new release and copy its files over the old ones in the game folder (Linux: including
`reticulayer-wine.dll`). Your launch options stay as they are. Read the release notes first: they say when something
needs your attention.

## Other mods

- **SimsModLoader** (`winmm.dll`) uses another file name and works together with Reticulayer: both load, and every
  mod loads.
- **Another mod that also comes as `msvfw32.dll`:** keep that mod's file, and copy Reticulayer's `msvfw32.dll` into
  the game folder under the name `version.dll` instead. Both mods then load. On Linux, the launch options become
  `WINEDLLOVERRIDES="version=n,b;vulkan-1=n,b" %command%`.

## Uninstalling

Close the game and delete these from the game folder:

- `msvfw32.dll` (or `version.dll`, if you installed it under that name)
- `reticulayer.dll`, `reticulayer.ini`, and on Linux `reticulayer-wine.dll`
- `VkLayer_reticulayer.json` (Reticulayer makes this file itself at each start)
- the `reticulayer` folder (the logs)

**EA app (or any game under `C:\Program Files`):** Reticulayer keeps its logs and `VkLayer_reticulayer.json` in
`%LOCALAPPDATA%\Reticulayer` instead (paste it into File Explorer's address bar); delete that folder too.

**Linux:** also clear the launch options. Reticulayer leaves one registry entry inside the game's Proton folder; it
does nothing once the files are gone.

The game is then exactly as it was before. If anything looks wrong in your saved games, put back your backup (see
[step 1](#1-back-up-your-saved-games)).

## When something goes wrong

### Nothing looks different

- Check that `msvfw32.dll` and `reticulayer.dll` are in the game folder, next to `Sims.exe`.
- Press **Ctrl+F11**: the picture improvements may be switched off (also check `enabled` in `reticulayer.ini`).
- Is there a `reticulayer` folder in the game folder (EA app: `%LOCALAPPDATA%\Reticulayer`)? If not, Reticulayer
  did not start at all. On Linux, check the launch options (see [step 4](#4-copy-the-files)).
- **Linux:** if `reticulayer\reticulayer_proxy.log` says that Proton used its own graphics files instead of
  Reticulayer's, make sure the launch options contain `vulkan-1=n,b`.

### It worked before, but not after a game update

Open `reticulayer\reticulayer.log` and look near the end for a line starting with `WARNING Reticulayer`. It means the
update changed the game in a way Reticulayer does not know yet, and the affected improvements switched themselves off.
The game still runs. Please report it (see below).

### The game does not start, or crashes

Remove Reticulayer (see [Uninstalling](#uninstalling)) and start the game again. If it now works, please report the
problem with the log files. To narrow it down, you can also try turning off `res_1080_15x`, `native_res` and
`fast_sprites` in `reticulayer.ini` one at a time.

### Reporting a bug

Open an issue on the [GitHub page](https://github.com/lotharsm/reticulayer/issues) and include:

- the Reticulayer version (in the zip's name, and at the top of each session in `reticulayer.log`);
- what you saw and what you were doing, with a screenshot if it helps;
- `reticulayer\reticulayer_proxy.log`, and the last section of `reticulayer\reticulayer.log` (each game start adds a
  section beginning with `==== reticulayer`); on Linux also `reticulayer\vulkan_loader.log`. With the EA app, these
  files are in `%LOCALAPPDATA%\Reticulayer`.

The log keeps only the important lines. If you are asked for a full log, remove the `;` in front of `verbose_log` in
`reticulayer.ini`, set it to 1, and play until the problem shows. Set it back afterwards: the full log grows quickly.

The logs contain the path of your game folder, which may include your user name. Edit it out if you like.

## Questions and answers

**Does Reticulayer change my game files?**
No. It only adds its own files next to the game (and, for a game under `C:\Program Files`, a folder for its logs in
`%LOCALAPPDATA%`). Delete them and the game is exactly as before.

**Is it safe for my saved games?**
Reticulayer never writes to your saved games folder. But the game saves lot pictures and Sim portraits the way they
look on screen, so a drawing bug could end up in them. That is why you should keep a backup while Reticulayer is in
beta.

**Does it make the game slower?**
Reticulayer does a lot of extra drawing. A gaming graphics card handles it easily: at 4K the game holds 60 frames per
second on a lot, where it would often drop to 30 without Reticulayer. Integrated graphics (built into the processor)
can be slower with it. To compare, press Ctrl+F11 while you play.

**Why Comic Sans?**
The Sims draws its interface text in Comic Sans MS. Reticulayer redraws exactly that font, just sharper. A copy of
the font is built into Reticulayer, so it does not need to be installed on your computer.

**Does it work with the expansion packs?**
Yes. Reticulayer was made and tested with the full Legacy Collection, every expansion pack included.

**Does it work on Steam Deck?**
It has not been tested there.
