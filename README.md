# Reticulayer

*Reticulating pixels for modern screens.*

**Reticulayer makes The Sims Legacy Collection look sharp and smooth on today's high-resolution screens**, without
touching a single game file.

The game draws its art at a fixed resolution and blows it up pixel for pixel. On a 1440p or 4K screen that means
blocky objects, jagged walls, staircase edges and chunky text. Reticulayer steps in between the game and your graphics
card and redraws all of it properly: smooth surfaces, clean outlines, crisp text.

> [!WARNING]
> **Reticulayer is beta software.** It changes how the game draws, and the game saves some of what it draws (lot
> pictures, Sim portraits) into your saved games. A bug can therefore end up in your user data. **Back up your user data
> before you install it** (see [Installation](#installation)), and keep the backup.

## Screenshots

Taken at 4K (3840x2160). Click a picture to see it at full size.

### Conversations
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Conversations without Reticulayer](docs/screenshots/talk-without.png) | ![Conversations with Reticulayer](docs/screenshots/talk-with.png) |

### A day at the beach
| Without Reticulayer | With Reticulayer |
|---|---|
| ![A day at the beach without Reticulayer](docs/screenshots/beach-without.png) | ![A day at the beach with Reticulayer](docs/screenshots/beach-with.png) |

### Furniture and floors
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Furniture and floors without Reticulayer](docs/screenshots/living-without.png) | ![Furniture and floors with Reticulayer](docs/screenshots/living-with.png) |

### Wall edges
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Wall edges without Reticulayer](docs/screenshots/kitchen-without.png) | ![Wall edges with Reticulayer](docs/screenshots/kitchen-with.png) |

### Dining patio
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Dining patio without Reticulayer](docs/screenshots/dining-without.png) | ![Dining patio with Reticulayer](docs/screenshots/dining-with.png) |

### Walls and stairs
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Walls and stairs without Reticulayer](docs/screenshots/stairs-without.png) | ![Walls and stairs with Reticulayer](docs/screenshots/stairs-with.png) |

### Fences and plants
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Fences and plants without Reticulayer](docs/screenshots/fence-without.png) | ![Fences and plants with Reticulayer](docs/screenshots/fence-with.png) |

### Control panel
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Control panel without Reticulayer](docs/screenshots/clock-without.png) | ![Control panel with Reticulayer](docs/screenshots/clock-with.png) |

### Neighborhood
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Neighborhood without Reticulayer](docs/screenshots/neighborhood-without.png) | ![Neighborhood with Reticulayer](docs/screenshots/neighborhood-with.png) |

## Features

### Smooth surfaces, crisp outlines
Floors, walls, furniture, plants and terrain are filtered smoothly inside, while their cut-out edges stay clean
instead of turning blurry or fringed. Outlines follow the shape of the art rather than its pixel grid, and curved
walls get smooth edges instead of stair steps.

### Enlarged with AMD FSR 1
Objects, the neighborhood view, pictures, buttons and icons are enlarged with AMD FidelityFX Super Resolution 1
(FSR 1), which keeps edges sharp and details intact, without bright or dark rims around them. A gentle sharpening
brings back the fine pattern of walls, floors and fabrics. Busy art such as foliage keeps its natural look, and
see-through things like curtains and water fade softly.

### Clean speech bubbles
The thought and speech bubble icons are drawn with smooth ink lines instead of grey, blocky steps.

### Smooth edges in the world
After the game has drawn a scene, Reticulayer smooths the staircase along long straight edges, along the outlines of
objects and along the creases where a wall meets its top or the floor. Only the edges are touched; everything else
stays as sharp as it was.

### No more seams
Walls, floors and large objects are built from separate tiles, and the game shows a hard step wherever two tiles meet.
Reticulayer blends those seams away, and closes the tiny pinholes that can appear in dense foliage.

### Sharp text and interface
Every letter of the interface is redrawn from the real Comic Sans MS font at your screen's size, instead of being
blown up from tiny pre-drawn letters: menus, dialogs, labels and the Simoleon sign all come out crisp. Small panels
such as the clock, the needs and tooltips are drawn at your screen's full sharpness too.

### A bigger interface at 1920x1080
At 1920x1080 the game normally shows its interface at its smallest size. Reticulayer gives the 1920x1080 setting the
layout the game uses for larger screens, so everything is drawn 1.5 times as large.

### Your screen's resolution from the first start
Without a saved resolution (on the first start, or after the saved games were cleared) the game starts at 1024x768.
With Reticulayer it starts at your screen's current resolution instead. A resolution you choose in the game's options,
1024x768 included, is kept as before.

### 60 frames per second on a lot
On a lot at 4K with V-Sync on, the game often drops to 30 frames per second, because it waits for the graphics card
before it starts on the next picture. Reticulayer lets it work one picture ahead, so it holds 60. The price is a
delay of at most one picture (1/60 of a second) between a click and what you see.

### Shorter pauses when zooming
When you zoom in or out, the game prepares all of its pictures for the new zoom level and pauses for a moment.
Reticulayer does that work faster, with exactly the same result, so the pauses are shorter.

### Easy to compare, easy to remove
- **Ctrl+F11** switches Reticulayer's improvements on and off while you play, to compare.
- `reticulayer.ini` can start Reticulayer switched off, and turn off each of its three changes to the game itself (the
  bigger interface at 1920x1080, your screen's resolution at the first start, the shorter zoom pauses).
- Nothing in the game folder is changed or replaced; remove the files and the game is exactly as before.

## Requirements
- **The Sims Legacy Collection** (Steam release; tested with game version 1.10.7, see
  [Tested game versions](TECHNICAL.md#tested-game-versions)).
- **Windows 10 or later**, or **Linux with Proton / Wine**.
- A graphics card that supports Vulkan (most graphics cards of the last ten years do). On the rare card that lacks a
  feature they need, the seam blending and pinhole filling are left out; everything else still works.

## Installation
**First, back up your user data.** Your neighbourhoods, families, lots and options are in the folder `The Sims 25`
under `Saved Games\Electronic Arts` in your Windows user folder (paste `%USERPROFILE%\Saved Games\Electronic Arts`
into File Explorer's address bar to get there). Copy the whole `The Sims 25` folder somewhere safe. To go back, close
the game and put the copy in its place.

Download the zip of the latest release from the [Releases](https://github.com/lotharsm/reticulayer/releases) page and
unzip it (or build it yourself, see [Building from source](#building-from-source); the files are then in `out\`). Copy
into the game folder, next to `Sims.exe`:

- `msvfw32.dll` and `reticulayer.dll`
- `reticulayer.ini` (optional, only needed to change a setting)
- on Linux with Proton / Wine also `reticulayer-wine.dll`

On Linux, also set the game's launch options in Steam (Properties > General) to
`WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%`, so that Proton uses Reticulayer's files instead of its own
files of the same name.

If another mod already puts an `msvfw32.dll` in the game folder, keep that one and copy Reticulayer's `msvfw32.dll` as
`version.dll` instead (on Linux, use `WINEDLLOVERRIDES="version=n,b;vulkan-1=n,b" %command%` then). Both mods then load.

Start the game as usual. Reticulayer switches itself on for The Sims only and leaves every other program alone.

## Troubleshooting
Reticulayer writes its logs into the `reticulayer\` folder next to `Sims.exe`:

- `reticulayer.log`: what Reticulayer did while you played. Each game start adds a section that begins with
  `==== reticulayer <version> session`. Once the game shows its first picture, the section has one of these lines:
  - `Reticulayer <version>: all 33 game shaders recognised, filter override ON (Ctrl+F11 toggles)`: everything
    works.
  - `WARNING Reticulayer <version>: game shaders #... not seen before the first frame (game updated?)`: the game has
    changed (most likely an update), and some of Reticulayer's improvements are off. Please report it.
  - Lines with `UNKNOWN module` in them are normal: they are parts of the game that Reticulayer leaves alone.
- `reticulayer_proxy.log`: how Reticulayer started. Rewritten at each start. If `reticulayer.log` has no section for
  your start, look here first.
- `vulkan_loader.log` (Linux only): messages from the graphics system, useful in bug reports.

If nothing changes in game:

- Check that `msvfw32.dll` and `reticulayer.dll` are next to `Sims.exe`, and press **Ctrl+F11** in case the
  improvements are switched off.
- No `reticulayer\` folder at all: Reticulayer did not start. On Linux, check the launch options (see
  [Installation](#installation)).
- On Linux, `reticulayer_proxy.log` says when Proton used its own graphics files instead of Reticulayer's: add
  `vulkan-1=n,b` to the launch options.

To report a bug, open an issue on GitHub with the Reticulayer version, what you saw, and `reticulayer_proxy.log`
plus the last section of `reticulayer.log`. The logs contain the path of your game folder, which may include your
user name.

## Uninstalling
Delete `msvfw32.dll` (or `version.dll`), `reticulayer.dll`, `reticulayer.ini`, `reticulayer-wine.dll`,
`VkLayer_reticulayer.json` and the `reticulayer\` folder from the game folder. With Proton / Wine, also remove the
launch option. Reticulayer also leaves one registry entry in the game's Proton prefix; it does nothing once the files
are gone ([TECHNICAL.md](TECHNICAL.md#wine--proton) says how to remove it).

## Building from source
Only needed if you want to change Reticulayer yourself; to play, the release zip is all you need. You need Visual
Studio 2017 or newer (any edition, or the Build Tools) with the C++ x86 build tools. `build.bat` finds it by itself.

- `build.bat` builds `reticulayer.dll`, `msvfw32.dll` and `reticulayer-wine.dll` into `out\`.
- `test.bat` runs the test suite on your graphics card, using the shaders it extracts from your own `Sims.exe`.
[TECHNICAL.md](TECHNICAL.md) explains how everything works, every setting, and the build and tests in detail.

## Licence
No licence has been chosen for Reticulayer yet. Parts by others keep their own terms; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The Sims is a trademark of its owner. Reticulayer is an unofficial
fan project.
