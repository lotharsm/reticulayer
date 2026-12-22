# Reticulayer

*Reticulating pixels for modern screens.*

**Reticulayer makes The Sims Legacy Collection look sharp and smooth on today's high-resolution screens**, without
changing a single game file.

The game draws its art at a fixed size and blows it up pixel by pixel. On a 1440p or 4K screen that means blocky
objects, jagged walls and chunky text. Reticulayer sits between the game and your graphics card and redraws all of it
properly: smooth surfaces, clean outlines, crisp text.

> [!WARNING]
> **Reticulayer is beta software.** The game saves some of what it draws (lot pictures, Sim portraits) into your saved
> games, so a bug can end up there. **Back up your saved games before you install it**, and keep the backup. The
> [Player guide](GUIDE.md#1-back-up-your-saved-games) shows how.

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

## What you get

- **Smooth surfaces, crisp outlines.** Floors, walls, furniture, plants and terrain look smooth instead of blocky, and
  their edges stay clean instead of turning blurry or fringed.
- **Sharp enlargement with AMD FSR 1.** Objects, the neighbourhood, pictures, buttons and icons are enlarged with AMD
  FidelityFX Super Resolution 1, which keeps edges sharp and details intact.
- **Fewer jagged edges and seams.** Long straight edges, object outlines and wall corners are smoothed, and the hard
  steps where wall and floor tiles meet are blended away.
- **Clean speech bubbles.** The thought and speech bubble icons have smooth ink lines.
- **Sharp text and interface.** Every letter is redrawn from the real Comic Sans MS font at your screen's size, and
  small panels such as the clock and the needs are drawn at full sharpness. The control panel (without the Buy
  catalog) and the buttons and bars of the neighborhood screens are drawn anew as smooth shapes.
- **A bigger interface at 1920x1080.** Everything is drawn 1.5 times as large instead of at the game's smallest size.
- **Your screen's resolution from the first start**, instead of 1024x768. A resolution you choose in the game's
  options is kept.
- **A higher frame rate on lots**, where the game would often drop to 30 frames per second at 4K.

## Install

You need **The Sims Legacy Collection** from **Steam** or the **EA app** (both tested with game version 1.10.7) on
**Windows 10 or later**, or from Steam on **Linux with Proton**, and a graphics card that supports Vulkan (most
graphics cards of the last ten years do).

1. **Back up your saved games** ([how](GUIDE.md#1-back-up-your-saved-games)).
2. Download the zip of the latest release from the [Releases](https://github.com/lotharsm/reticulayer/releases) page
   and unzip it.
3. Open the game folder: in Steam, right-click The Sims Legacy Collection and choose **Manage > Browse local files**;
   for the EA app it is `C:\Program Files\EA Games\The Sims Legacy` unless you chose another folder. Copy
   `msvfw32.dll`, `reticulayer.dll` and `reticulayer.ini` into that folder, next to `Sims.exe`.
4. **Linux only:** also copy `reticulayer-wine.dll`, and set the game's launch options (Steam: right-click the game >
   **Properties > General**) to:

       WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%

5. Start the game as usual.

The [Player guide](GUIDE.md) covers each step in more detail, plus updating, settings, other mods, uninstalling and
what to do when something goes wrong.

## Settings

Everything is switched on out of the box. `reticulayer.ini` has five settings, for players who want to turn something
off: Reticulayer's picture improvements as a whole, the redrawn buttons and bars, and each of its three changes to the
game itself (the bigger interface at 1920x1080, your screen's resolution at the first start, the shorter zoom pauses).
See [Settings](GUIDE.md#settings) in the Player guide.

## Help and bug reports

See [When something goes wrong](GUIDE.md#when-something-goes-wrong) in the Player guide. To report a bug, open an
issue on GitHub with the Reticulayer version, what you saw, and the log files described there.

## For developers

How Reticulayer works, the game versions it was tested on, and how to build and test it: [TECHNICAL.md](TECHNICAL.md).

## Licence

No licence has been chosen for Reticulayer yet. Parts by others keep their own terms; see
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The Sims is a trademark of its owner. Reticulayer is an unofficial
fan project.
