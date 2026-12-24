# Working on Reticulayer

Notes for coding agents. [TECHNICAL.md](TECHNICAL.md) explains how everything works; read its section on a feature
before you change that feature. This file has only what you need to know first, and the rules that the code does not
show.

## What it is

Reticulayer makes The Sims Legacy Collection (32-bit, Vulkan) look sharp and smooth on high-resolution screens, without
changing a file of the game. Players copy these files next to `Sims.exe`:

- `msvfw32.dll`, the proxy: the game loads it in place of the Windows DLL of that name. It switches the layer on and
  makes the few changes to the game's own code and memory (`fast_sprites`, `smooth_sims`, `res_1080_15x`, `native_res`,
  mouse cursors).
- `reticulayer.dll`, the Vulkan layer: it patches the game's shaders (SPIR-V) and redraws text, UI pictures and catalog
  icons.
- `reticulayer.ini`, the player settings.
- `reticulayer-wine-addon.dll`, only under Wine / Proton: the official Vulkan loader as a resource.

It must keep working on the Steam and the EA app build of the game, on Windows 10 or later and (Steam build) on Linux
with Proton.

## Where things are

- `reticulayer.cpp` is the layer's only translation unit: the Vulkan hooks, and it includes the `rl_*.h` parts,
  `spvpatch.h` (the shader patcher), `textredraw.h`, `picredraw.h` and `catalog.h`. TECHNICAL.md "Build" lists
  each file.
- `proxy/reticulayer_proxy.cpp` is the proxy's only one, with `smoothsims.h`, `cursors.h`, `cursorart.h`.
- `rl_config.h` holds the settings and each feature's built-in values (`kDef...`).
- Shapes of the UI pictures: `uipictures.txt`, plain text with the format explained at its top; the build packs it.
- Tests: `test.bat` with `ovtest.cpp` (the layer on the GPU against CPU models), `trtest.cpp` (text, pictures, icons)
  and `proxy/ratest.cpp` (the proxy).

## Build and test

    build.bat
    test.bat

- Both run from any folder and return 0 on success. A good test run has `ALL TESTS PASSED` and no `FAIL`.
- `build.bat` needs Visual Studio with the C++ x86 tools. It writes to `out\`.
- `test.bat` needs a Vulkan graphics card and the game. It takes the shaders from `Sims.exe` (`SIMS_EXE`, else the one
  a folder up) and stops without them. It also reads files from the game folder, one folder up; without those it skips
  checks and still passes, so look for `skipped` in its output.
- The tests never start the game and never touch an installed copy.
- Before a rebuild for a new feature, compare `git submodule status` with the newest commit of the Vulkan headers. If
  they moved: `git submodule update --remote vendor/vulkan-headers`, build, test, and commit that on its own.

## Rules for the code

- **Never put anything from the game into the repository**: no shaders, pictures, sounds, fonts or program code. Read it
  at run time from the player's own copy. Tables of numbers (sizes, hashes, sprite numbers), the byte patterns by which
  the proxy finds its places in the game's code, and the screenshots in `docs/` are fine. Do not add Microsoft's Comic
  Sans either; an installed copy may be used, and Comic Relief is bundled.
- **Nothing is written into the game folder.** Logs and everything else go through `OutDir` (`rl_outdir.h`).
- **Changes to the game's code or memory** are found by their bytes or by an import's name, never by a fixed address,
  and are checked fully before anything is written. If something does not match, that feature stays off, says why in
  the log, and the game runs on.
- **A new or changed patch of that kind** also updates "Tested game versions" in TECHNICAL.md in the same commit. Write
  "tested" only for what was run on that build. A build there is one that Steam or the EA app installs.
- **When the layer cannot do something**, it leaves the game's own picture as it is. It must not crash the game.
- **Settings**: picture features get no player key in `[filter]` (`ui_redraw` is the one exception). They are always
  on, with a key in the harness's `[test]` section. TECHNICAL.md "Settings" lists all keys.
- **Logs stay short** by default: `LogC` is always written; `Log` only with `verbose_log=1`, or when the line reports a
  problem (`FAILED`, `WARNING`, `NOT `).
- **Redrawn pictures match the originals as closely as possible**: same outline, position and tones, nothing added,
  nothing left out. Look at every button state, enlarged. What does not trace cleanly is drawn by hand. A redrawn
  picture does not go through the upscale filter as well.
- **Vulkan 1.0**: the game asks for version 1.0, so anything newer needs a check and a way to do without.
- Prefer the smallest change that solves the problem, and remove what it makes unnecessary. New logic needs a check in
  one of the test programs.

## Rules for the text

- README, GUIDE, THIRD_PARTY_NOTICES, the comments in `reticulayer.ini` and release notes are for players: plain
  language, short sentences, no jargon. Technical detail belongs in TECHNICAL.md.
- TECHNICAL.md has no dates.
- Documentation and comments wrap at 120 characters.
- A change that players notice also updates README and GUIDE; a new part from someone else also updates
  THIRD_PARTY_NOTICES.md, and its licence must fit the MIT License.

## Files and commits

- `.gitattributes` turns off line-ending conversion. `build.bat`, `test.bat`, `known_shaders.h` and
  `proxy/reticulayer_proxy.cpp` are CRLF, all other text files are LF. Keep it that way: many tools change it without a
  word.
- One commit per task. Every commit that touches code must build and pass the tests from a clean checkout, for example a
  temporary `git worktree` with `SIMS_EXE` set.
- Commit, push, tag, release and install into the game folder only when the user asks for it.
- Starting the game is also the user's decision. If asked to: copy the saved games first, quit without saving, and
  replace the DLLs only while the game is closed.
