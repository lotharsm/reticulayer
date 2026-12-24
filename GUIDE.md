# Reticulayer: Player guide

This guide shows you how to install, use and remove Reticulayer. You don't need any technical knowledge: if you can copy
files into a folder, you can install it.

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

Reticulayer is still being tested (beta). The game stores some of the pictures it shows, such as lot pictures and Sim
portraits, in your saved games, so a mistake in the picture can end up there. Make a copy first, so that you can always
go back.

**Windows:** open File Explorer, paste `%USERPROFILE%\Saved Games\Electronic Arts` into the address bar and press
Enter. Copy the folder `The Sims 25` somewhere safe, for example to your desktop or a USB stick.

**Linux (Proton):** the saved games are inside Steam's folder for the game, at
`steamapps/compatdata/3314060/pfx/drive_c/users/steamuser/Saved Games/Electronic Arts/The Sims 25` in your Steam
library. Copy the `The Sims 25` folder somewhere safe.

To go back to the backup later: close the game, delete the `The Sims 25` folder and put your copy in its place.

### 2. Download Reticulayer

Go to the [Releases](https://github.com/lotharsm/reticulayer/releases) page and download the newest zip file. Its name
is `reticulayer-` followed by the version number. Then unzip it (on Windows, right-click the file and choose
**Extract All**).

### 3. Find the game folder

**Steam:** right-click **The Sims Legacy Collection** in your library and choose **Manage > Browse local files**. The
folder that opens holds `Sims.exe`: this is the game folder.

**EA app:** the game folder is `C:\Program Files\EA Games\The Sims Legacy`, unless you chose another folder when
installing the game. Windows asks for permission when you copy files there; that is expected.

### 4. Copy the files

Copy these files from the zip into the game folder, next to `Sims.exe`:

- `msvfw32.dll`
- `reticulayer.dll`
- `reticulayer.ini` (the settings; without this file, everything is simply switched on)

**Linux (Proton) only:** also copy `reticulayer-wine-addon.dll`, then tell Proton to use Reticulayer's files: in Steam,
right-click the game, choose **Properties > General**, and type this into **Launch options**:

    WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%

### 5. Play

Start the game from Steam or the EA app as usual. Reticulayer starts together with the game. It does nothing to your
other programs.

## Checking that it works

**Look at the game.** It should look smooth and sharp, with crisp text. Press **Ctrl+F11** while you play to switch the
picture improvements off, and press it again to switch them back on. The difference is easiest to see when you zoom in
all the way.

**Still not sure?** Reticulayer writes down what it does in a text file, the log file:

1. Start the game once and close it again.
2. Open the folder with the log files: paste `%LOCALAPPDATA%\Reticulayer` into the address bar of File Explorer and
   press Enter. On Linux, and with version 0.9.4 or older, it is somewhere else: see
   [Where the log files are](#where-the-log-files-are).
3. Open `reticulayer.log` with a text editor such as Notepad.
4. Near the end, look for a line that has `Reticulayer` right after the time in square brackets and ends with `filter
   override ON (Ctrl+F11 toggles)`. If this line also says `all 33 game shaders recognised`, everything works.

## Settings

Everything is already switched on, and most players never need to change anything. To turn something off:

1. Close the game.
2. Open `reticulayer.ini` in the game folder with a text editor such as Notepad.
3. Find the line with the setting, for example `;ui_redraw=1`. The `;` at the start means that the line is not used.
4. Delete the `;` and change the `1` to `0`: `ui_redraw=0`. (`0` means off, `1` means on.)
5. Save the file and start the game.

| Setting | What happens when you set it to `0` |
|---|---|
| `enabled` | The picture improvements are off when the game starts. You can still switch them on with Ctrl+F11, except for the sharper small panels (clock, needs). The last four settings in this table keep working. |
| `ui_redraw` | The buttons and symbols of the control panel, the Buy catalog, the neighborhood and family screens and the message boxes are no longer drawn fresh. The same goes for the objects in the Buy and Build catalogs, the speech and thought bubbles, the little pictures in them, and the mouse pointers. The boxes of the round menu get their stepped corners back. Reticulayer makes the game's own pictures bigger instead, so they look a little softer. |
| `res_1080_15x` | If you play at 1920x1080, buttons and text stay as small as the game normally shows them. |
| `native_res` | The first time you play, the game starts at its own small size (1024x768) instead of the size of your screen. |
| `fast_sprites` | The short pauses when you zoom become a little longer. |
| `smooth_sims` | Sims and pets move in small jerks again, about 24 steps per second, as in the original game. |

The last four change how the game itself works, but only while it is running: your game files stay untouched. If you
have a problem with the game, try turning these off first.

## Updating to a new version

1. Read what's new on the [Releases](https://github.com/lotharsm/reticulayer/releases) page. It also says if you need to
   do anything special.
2. If you changed any settings, write them down: the new `reticulayer.ini` replaces your old one.
3. Close the game.
4. Download the new zip file, unzip it and copy the files into the game folder, as when you installed it. Let them
   replace the old ones. On Linux, copy `reticulayer-wine-addon.dll` too; the launch options stay as they are.

## Other mods

- **SimsModLoader** (`winmm.dll`) works together with Reticulayer. You don't have to do anything.
- **Another mod also has a file called `msvfw32.dll`:** two files in a folder can't have the same name. Keep the other
  mod's file. Rename Reticulayer's `msvfw32.dll` to `version.dll` and copy it into the game folder under that name. Both
  mods then work. On Linux, use these launch options instead:
  `WINEDLLOVERRIDES="version=n,b;vulkan-1=n,b" %command%`

## Uninstalling

Close the game and delete these from the game folder:

- `msvfw32.dll` (or `version.dll`, if you renamed it because of another mod)
- `reticulayer.dll`, `reticulayer.ini`, and on Linux `reticulayer-wine-addon.dll`
- from versions up to 0.9.4, if you find them there: the file `VkLayer_reticulayer.json`, the folder `reticulayer`, and
  on Linux the file `reticulayer-wine.dll`

Then paste `%LOCALAPPDATA%` into the address bar of File Explorer, press Enter and delete the folder `Reticulayer` there
(on Linux, see [Where the log files are](#where-the-log-files-are)). It holds the log files.

**Linux:** also remove the launch options. One small entry stays behind in the settings that Proton keeps for the game.
It does nothing once the files are gone.

The game is then as it was before. If anything looks wrong in your saved games, put back the copy you made (see
[step 1](#1-back-up-your-saved-games)).

## When something goes wrong

### Nothing looks different

- Check that `msvfw32.dll` and `reticulayer.dll` are in the game folder, next to `Sims.exe`.
- Press **Ctrl+F11** in the game. The picture improvements may be switched off. If that helps, also check the setting
  `enabled` in `reticulayer.ini`.
- Look for the folder with the log files (see [Where the log files are](#where-the-log-files-are)). If it isn't there,
  Reticulayer did not start at all. Copy the files again.
- **Linux:** check that the launch options are exactly as in [step 4](#4-copy-the-files). Both parts, `msvfw32=n,b` and
  `vulkan-1=n,b`, are needed.

### It worked before, but not after a game update

The update probably changed something that Reticulayer doesn't know yet. The improvements that no longer fit then switch
themselves off, and the game still runs. To check, open the log file `reticulayer.log` (see [Checking that it
works](#checking-that-it-works)) and look near the end for a line that has `WARNING Reticulayer` after the time in
square brackets. If you find one, please report it (see below).

### The game does not start, or crashes

1. Make a copy of the log files somewhere else (see [Reporting a bug](#reporting-a-bug)).
2. Remove Reticulayer (see [Uninstalling](#uninstalling)) and start the game again.
3. If the game works now, Reticulayer is the cause. Please report it and add the log files.

You can also help to find the cause: install Reticulayer again and turn off `res_1080_15x`, `native_res`,
`fast_sprites` and `smooth_sims` (see [Settings](#settings)) one after the other, to see which one makes the difference.

### Where the log files are

Reticulayer keeps its log files in your own user folder, not in the game folder:

- **Windows:** `%LOCALAPPDATA%\Reticulayer`. Paste this into the address bar of File Explorer and press Enter.
- **Linux:** `steamapps/compatdata/3314060/pfx/drive_c/users/steamuser/AppData/Local/Reticulayer`, in the Steam library
  where the game is installed.

Version 0.9.4 and older keep them in the folder `reticulayer` in the game folder. Only if the game can't write
there, as with the EA app, they are in your user folder too. After an update to a newer version you can delete that old
folder, and the file `VkLayer_reticulayer.json` next to `Sims.exe`: Reticulayer no longer uses them.

### Reporting a bug

Go to the [GitHub page](https://github.com/lotharsm/reticulayer/issues), click **New issue** (you need a free GitHub
account) and write down:

- which version of Reticulayer you use (it is in the name of the zip file);
- what you saw and what you were doing, with a screenshot if you can.

Please also add the log files (see [Where the log files are](#where-the-log-files-are)):

- `reticulayer_proxy.log`
- `reticulayer.log`
- on Linux also `vulkan_loader.log`

The log files contain the names of folders on your computer, and with them usually your user name. If you don't want
others to see it, open the files in a text editor and remove it.

If you are asked for a longer log, change the line `;verbose_log=0` in `reticulayer.ini` to `verbose_log=1` and
play until the problem happens. Change it back afterwards, because this file gets big quickly.

## Questions and answers

**Does Reticulayer change my game files?**
No. It only adds its own files. Delete them (see [Uninstalling](#uninstalling)) and the game is as it was before.

**Is it safe for my saved games?**
Reticulayer itself never changes your saved games. But the game stores lot pictures and Sim portraits the way they look
on screen, so a mistake in the picture could end up there. That is why you should keep a copy of your saved games.

**Does it make the game slower?**
Not on a computer with a gaming graphics card. On a 4K screen, the game even runs more smoothly on lots than without
Reticulayer (60 instead of often only 30 pictures per second). On a computer without a separate graphics card, as in
many laptops, the game can become slower. To compare, press Ctrl+F11 while you play.

**Which font does Reticulayer use?**
The game's own letters are drawn in Comic Sans, so Reticulayer uses Comic Sans too if your computer has it. Windows
computers normally do. If yours does not, as is common on Linux, Reticulayer uses Comic Relief, a free font that looks
almost the same and takes up the same space. Some letters differ slightly, for example the C and the E. Comic Relief comes
with Reticulayer, so you don't have to install anything.

**Does it work with the expansion packs?**
Yes. Reticulayer was made for and tested with the Legacy Collection, which includes all expansion packs.

**Does it work on Steam Deck?**
Nobody has tested it there yet.
