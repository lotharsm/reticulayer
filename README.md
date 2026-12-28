# Reticulayer

*Reticulating pixels for modern screens.*

**Reticulayer makes The Sims Legacy Collection look sharp and smooth on today's high-resolution screens**, without
changing a single game file.

The pictures in The Sims are more than 20 years old and very small. On a large modern screen the game simply makes
every dot bigger, so objects look blocky, walls look jagged and text looks rough. Reticulayer improves the picture
while you play: smooth surfaces, clean outlines, crisp text.

> [!WARNING]
> **Reticulayer is still being tested (beta).** The game stores some of the pictures it shows, such as lot pictures and
> Sim portraits, in your saved games. If Reticulayer makes a mistake, it can end up there too. **Make a copy of your
> saved games before you install it**, and keep that copy. The
> [Player guide](GUIDE.md#1-back-up-your-saved-games) shows how.

## Screenshots

Taken on a 4K screen (3840x2160). Click a picture to see it at full size.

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

### Fences and plants
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Fences and plants without Reticulayer](docs/screenshots/fence-without.png) | ![Fences and plants with Reticulayer](docs/screenshots/fence-with.png) |

### Control panel
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Control panel without Reticulayer](docs/screenshots/clock-without.png) | ![Control panel with Reticulayer](docs/screenshots/clock-with.png) |

### Mood bars and tabs
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Mood bars and tabs without Reticulayer](docs/screenshots/mood-without.png) | ![Mood bars and tabs with Reticulayer](docs/screenshots/mood-with.png) |

### Buy catalog
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Buy catalog without Reticulayer](docs/screenshots/catalog-without.png) | ![Buy catalog with Reticulayer](docs/screenshots/catalog-with.png) |

### Mouse pointers
Enlarged three times.

| Without Reticulayer | With Reticulayer |
|---|---|
| ![Mouse pointers without Reticulayer](docs/screenshots/pointers-without.png) | ![Mouse pointers with Reticulayer](docs/screenshots/pointers-with.png) |

### Font rendering
| Without Reticulayer | With Reticulayer |
|---|---|
| ![Font rendering without Reticulayer](docs/screenshots/text-without.png) | ![Font rendering with Reticulayer](docs/screenshots/text-with.png) |

## What you get

- **Smooth surfaces, clean outlines.** Floors, walls, furniture, plants and the ground look smooth instead of blocky,
  and their edges stay sharp.
- **Fewer jagged edges.** Long straight edges, the outlines of objects and the corners of walls are smoothed. You no
  longer see hard lines where two pieces of wall or floor meet.
- **Sharper pictures.** Objects, the neighborhood, buttons and icons stay sharp when they are made bigger.
- **Clean speech bubbles.** Speech and thought bubbles and the little pictures in them are drawn fresh with smooth
  outlines.
- **Crisp text.** Every letter is drawn fresh at the right size for your screen, in a font that closely matches the
  game's.
- **A sharper interface.** The buttons and symbols of the control panel (with the Buy catalog, the camera and the
  album), of the neighborhood and family screens and of message boxes are drawn fresh with smooth lines. The objects in
  the Buy and Build catalogs show much more detail, also those of the mod The Sims: Seasons. Very small objects, such as
  a pet bowl, get clean outlines there. The boxes of the round menu have smooth corners. Photos and painted pictures
  stay as they are. Small panels such as the clock and the needs are sharp too.
- **Smooth mouse pointers.** The hand, the arrows and the game's other mouse pointers have clean edges on screens where
  Windows makes them bigger.
- **Bigger buttons and text at 1920x1080.** Everything is 1.5 times as large, so it is easier to see and click.
- **The right screen size from the start.** The first time you play, the game starts at the size of your screen. If you
  choose another size in the game's options, it stays that way.
- **Smoother movement.** On a 4K screen, the game often shows only 30 pictures per second on lots. With Reticulayer and
  a gaming graphics card, it shows 60.
- **Sims that move smoothly.** In the original game, Sims and pets move in small jerks: only 24 times per second, no
  matter how fast your computer is. With Reticulayer, they move up to 60 times per second, and so do the things they
  carry. The game itself doesn't run any faster. Cars still move as before.

## Install

You need **The Sims Legacy Collection** from **Steam** or the **EA app** (both tested with game version 1.10.7) on
**Windows 10 or later**, or from Steam on **Linux with Proton**. Most graphics cards of the last ten years work (they
must support a technology called Vulkan).

1. **Make a copy of your saved games** ([how](GUIDE.md#1-back-up-your-saved-games)).
2. Download the newest zip file from the [Releases](https://github.com/lotharsm/reticulayer/releases) page and unzip
   it.
3. Open the game folder: in Steam, right-click The Sims Legacy Collection and choose **Manage > Browse local files**;
   for the EA app it is `C:\Program Files\EA Games\The Sims Legacy` unless you chose another folder. Copy
   `msvfw32.dll`, `reticulayer.dll` and `reticulayer.ini` into that folder, next to `Sims.exe`.
4. **Linux only:** also copy `reticulayer-wine-addon.dll`, and set the game's launch options (Steam: right-click the
   game > **Properties > General**) to:

       WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%

5. Start the game as usual.

The [Player guide](GUIDE.md) explains each step in more detail. It also covers updating, settings, other mods,
uninstalling and what to do when something goes wrong.

## Settings

Everything is already switched on, so you don't have to set anything. If you want to turn something off, you can do that
in the file `reticulayer.ini`:

- all picture improvements at once
- the freshly drawn buttons and bars
- the bigger buttons and text at 1920x1080
- the right screen size at the first start
- the shorter pauses when you zoom
- the smoother movement of Sims and pets

See [Settings](GUIDE.md#settings) in the Player guide.

## Help and bug reports

If something doesn't work, see [When something goes wrong](GUIDE.md#when-something-goes-wrong) in the Player guide. It
also explains how to report a problem and what to send along.

## For developers

[TECHNICAL.md](TECHNICAL.md) explains how Reticulayer works inside, which game versions it was tested with, and how to
build and test it.

## Licence

Reticulayer is free to use, change and share under the [MIT License](LICENSE). Some parts were made by others and have
their own terms; see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The licence gives you no rights to the game, its
artwork or its trademarks. Reticulayer is an unofficial fan project. The Sims is a trademark of its owner.
