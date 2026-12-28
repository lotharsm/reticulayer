# Reticulayer: how it works

This document describes the current code: how the layer is loaded, what each feature does to which of the game's draws,
the settings, the logs, Wine / Proton, and the build and tests. The filter arithmetic itself is described where it is
written: each feature's field in `struct Rule` in `spvpatch.h` carries its full description.

## Loading

The game is a 32-bit Vulkan program. Reticulayer is a Vulkan layer (`reticulayer.dll`, layer name
`VK_LAYER_reticulayer`) that the Vulkan loader places between the game and the driver.

`Sims.exe` imports `msvfw32.dll` (video codec functions), which is not a KnownDLL, so Windows looks for it in the game
folder first. The proxy (`proxy\reticulayer_proxy.cpp`) is that `msvfw32.dll`. It forwards every function to the
system's copy, and when it is loaded:

1. In any process other than the `Sims.exe` in its own folder, it does nothing more. If another copy of the proxy has
   already done the steps below in this process, neither does this one (see the fallback name below).
2. It creates `%LOCALAPPDATA%\Reticulayer` and writes what it does to `reticulayer_proxy.log` there. Everything the
   proxy and the layer write goes to this folder, nothing to the game folder, wherever the game is installed
   (`rl_outdir.h`, shared by both). Only if that folder cannot be made, for example because the variable is not set,
   they use `reticulayer\` next to `Sims.exe`.
3. With `DISABLE_RETICULAYER=1` set, it stops here.
4. If `reticulayer.dll` is there, it writes the layer manifest `VkLayer_reticulayer.json` to the folder of step 2 (only
   when its content differs; the manifest holds the full path of `reticulayer.dll` and names `DISABLE_RETICULAYER=1` as
   its disable variable; two installs of the game share it, each start writes its own path), then adds the manifest
   and its folder to `VK_ADD_LAYER_PATH` and the layer to `VK_INSTANCE_LAYERS`, for this process only. The file is named
   itself because the loader (1.3.250) finds nothing in a folder whose path has letters outside ASCII, as with a user
   name with an umlaut. Under Wine it also does the steps in [Wine / Proton](#wine--proton).
5. It applies `res_1080_15x` (see [1920x1080 at 1.5x](#1920x1080-at-15x)), `native_res` (see
   [The screen's resolution at first start](#the-screens-resolution-at-first-start)), `fast_sprites`
   (see [Faster sprite conversion](#faster-sprite-conversion-fast_sprites)) and `smooth_sims`
   (see [Smoother Sims](#smoother-sims-smooth_sims)), and hooks the loading of the mouse cursors
   (see [Mouse cursors](#mouse-cursors-ui_redraw)), with or without the layer.

**Fallback name `version.dll`.** For when another mod already uses `msvfw32.dll`, the same file also works renamed to
`version.dll`. `Sims.exe` imports that DLL too, it is not a KnownDLL either. The proxy exports the functions of both
DLLs (`proxy\version.def`), each forwarded to its own system DLL, whatever name it is installed under. With both names
installed, the first copy loaded marks the process (`RETICULAYER_PROXY` = the process id) and the other one only
forwards. `msvfw32.dll` is the default because other mods rarely use it, while `version.dll` is a common proxy name. The
other imports were checked as candidates too: the rest are KnownDLLs (`kernel32`, `user32`, `gdi32`, `shell32`, `ole32`,
`oleaut32`, `advapi32`, `imm32`), the game's own `steam_api.dll`, or widely used by other mods with many more exports
(`winmm.dll` 192, `wininet.dll` 327, `dwmapi.dll` with 74 exports by ordinal only). The game does not load `ddraw.dll`.

The layer itself checks the process again: it is active only in the `Sims.exe` next to it (or when the test harness
forces it). In any other process it passes every call straight through.

The layer never modifies the game's Vulkan objects. It creates its own twins (patched shader modules, pipelines, images,
descriptor sets) and binds them in place of the game's while recording. To know what to bind, it records what it needs
about the game's buffers, images, samplers, pipelines and descriptor sets as the game creates them. It changes what the
game asks for or is told in three places:

- at device creation it adds the `dualSrcBlend` feature when the GPU has it (written into the game's own
  `VkPhysicalDeviceFeatures2` when its chain has one);
- small colour targets that can be copied from can be copied into as well (for the panels, see `RtReadBackUsage`);
- the surface reports at least 3 images (see [Three swapchain images](#three-swapchain-images)).

## The game's shaders

`Sims.exe` contains 33 SPIR-V modules. `known_shaders.h` lists them by index (`#00` to `#32`) with their size and
FNV-1a 64 hash; the layer identifies each module the game creates by these two values. The ones the features use:

| Shader | Stage | Draws |
|---|---|---|
| `#15` | fragment | 2D: pictures, the neighborhood, buttons, icons, text, and the copies of finished images (the world) |
| `#21` | fragment | floors |
| `#22` | fragment | walls (colour plus a mask texture) |
| `#23` | fragment | speech bubbles and their icons |
| `#26`, `#27`, `#28` | fragment | objects (colour plus a depth texture) |
| `#31` | fragment | terrain (colour plus an 8-bit index texture) |

The game samples its textures with `NEAREST` filtering, so magnified art shows hard pixel steps.

## Features

Every feature runs as built in; the key in brackets switches it only in the test harness (see [Settings](#settings)).
Only the four proxy features and `ui_redraw` have a player setting.

### Sprites (`#21`, `#22`, `#23`, `#26`, `#27`, `#28`, `#31`)

For each targeted fragment shader the layer builds a patched copy (`spvpatch::PatchSmooth`) and a twin of every
pipeline that uses it. While the filters are on, draws bind the twin pipeline. The patch replaces the shader's texture
read; each shader's own discard test (alpha, mask, depth or index texture) is mirrored, so texels the game throws away
add no colour.

- **Smooth colour** (`smooth`, all seven): colour is filtered bilinearly from the texels the shader would keep, while
  alpha and coverage stay exactly as with `NEAREST`. Inside a sprite the colour is smooth; its cut-out edge is
  unchanged.
- **Smoother outlines** (`outline`, all seven): a pixel is drawn where the bilinear coverage of kept texels is at
  least one half, instead of where its nearest texel is kept. Outlines follow the art's shape instead of its texel
  grid.
- **Soft edges** (`soften`, walls): outside that outline, alpha falls from 1 to 0 within one screen pixel. These edge
  pixels store their depth slightly farther away (fixed 4 px of depth slope plus 0.002), so a wall cap drawn next to
  the wall face still covers them.
- **Wall Gauss** (`wall_gauss`, walls, with `fsr`): the coverage behind the soft edge is taken over the 12 EASU taps
  with Gauss weights (sigma 0.7 texels) instead of the 2x2 bilinear corners, so curved and cut wall edges lose their
  texel steps. Where the 12 taps hold one isolated texel (a lone texel or a 1-texel hole, as in iron fences) the cut
  stays bilinear, so those keep their size. Both rules give complementary wall tiles coverages that add up to 1, so
  seams stay closed.
- **End bias** (`endbias`, walls): the pixel column at the nearer end of each wall quad stores its depth slightly
  farther away, so at wall corners the wall that should be in front wins.
- **FSR 1** (`fsr`, all seven): the colour comes from AMD FidelityFX Super Resolution 1's edge-adaptive upscaler (EASU)
  over the kept texels, limited to the range of the four nearest kept texels, so there are no halos.
- **Sprite sharpen** (`sprite_sharp`, all seven): after EASU, the colour moves 0.25 of its distance away from the mean
  of the kept texels, scaled down so that no channel leaves the range of the four nearest kept texels (no halos, no
  hue shift). The same sharpen as `upscale_sharp`.
- **Coherence gate** (`fsr_coherence`, objects and terrain): EASU stretches its kernel along an edge only as far as the
  local gradients agree, so noisy art such as foliage gets a round kernel instead of swirls.
- **EASU alpha** (`fsr_alpha`, bubbles): the alpha of a drawn pixel is filtered by EASU too, so the half-transparent
  ink of the bubble icons is smooth instead of blocky.
- **Corner alpha** (`corner_alpha`, objects): the alpha of a drawn pixel is the bilinear alpha of the kept corners, so
  translucent art (curtains, water) fades smoothly. Fully opaque art stays exactly opaque.
- **Seam marks** (`seam_blend`, floors, walls, objects): every tile piece is its own draw and meets its neighbour with a
  full texel step. Pixels at a piece's left or right end (as on screen, also for a mirrored piece) write a mark into
  the world image's alpha through a second shader output (dual-source blending), so their colour and depth are
  unchanged. The world copy then blends across where two marked ends meet (see below).
- **Hole marks** (`hole_fill`, objects): opaque pixels of a draw magnified 2.62x or more write a different mark. The
  world copy fills the 1- and 2-pixel holes that overlapping draws of one object can leave between their outlines.

Seam and hole marks need dual-source blending on every device; without it they are left out and logged as not applied.

### Sprite cache (`sprite_cache`, `#21`, `#22`, `#26`)

When a floor, wall or object draw shows its texture at a whole scale, the patched shader computes the same result for the
same texel over and over. When every quad of a draw shows its texture at a whole scale from 2 to 8, unflipped,
axis-aligned, inside the texture and with its pixel centres exactly on the centres of a k-times copy, the draw reads a
copy instead: the patched result for that texture pair, baked once into a 16-bit colour image plus a small image with
the depth or mask texel and the mark. The draw then runs the game's own shader with nearest sampling on the copy, plus
the mark output.

Floors have one texture and so one copy image; their marks are in its alpha. The walls' soft edges push the depth back by
how faint they are, and the end bias depends on the slope of the wall on screen: the small image also holds the edge's
strength, and the draw works both biases out again. A wall reads a copy only when its colour and mask textures have the
same size. Against the filter, colours differ by at most 1 of 255 levels and wall depths by less than 0.00001. A screen
full of floors with 90 wall pieces at 3840x2160 and 2x takes 1.5 ms instead of 5.7 ms (Radeon RX 580, test harness).

The bake runs at the start of the next primary command buffer, after the asking draw's command buffer has been
submitted. Every other draw keeps the twin. A copy is dropped when either texture is uploaded again or destroyed, and
after 600 frames without a draw. Fixed tie-breaking in the patched shader (`Rule::tieBias`) makes the twin and the bake
decide texel ties the same way. Details: `rl_spcache.h`.

### Picture cache (`picture_cache`, `#15`)

The same idea for pictures: the neighbourhood, the loading screens and the large pictures of the menus stand still, but
the upscale filter worked them out again in every frame. A picture of at least 4,096 texels that is drawn at a whole
scale on exact pixel positions is enlarged once into an 8-bit copy, and later draws read the copy with the game's own
shader. Differences to the filter: at most 1 of 255 levels. A screen of 103 pictures at 3840x2160 takes 5.9 ms instead
of 23.8 ms (Radeon RX 580, test harness). Copies are made and dropped as the sprite cache's are.

### Pictures and UI (`#15`)

- **Upscale** (`upscale`): `#15` draws that magnify their texture (a screen pixel spans less than 0.8 texels, i.e.
  1.25x or more) get FSR 1 EASU for colour and alpha. The game's colour key (magenta) gives no colour. Pipelines that
  blend straight alpha get a straight-alpha variant of the shader.
- **Branch** (`upscale_branch`): the magnification test runs first and branches around the filter, so 1:1 copies and
  minified draws skip it. Same image, less GPU time.
- **Sharpen** (`upscale_sharp`): a single-pass sharpen after EASU, kept within the range of the nearby texels.
- **Soft** (`upscale_soft`): the result moves 0.3 of the way towards plain bilinear, so icon and text outlines blend
  into the background instead of ending in a hard step. Flat areas are unchanged.
- **Portraits** (`upscale_portraits`): images of 180x135 (the family portraits) take their own twin: no sharpen, soft
  0.4.

Known limit: the filter reads neighbouring texels up to the edge of the whole texture, not of the part a draw shows. A
magnified draw of one cell of an icon sheet could pick up some colour of the next cell in its outer half texel, if the
cells touch without a gap (not seen in the game so far; `ui_redraw` avoids it for the pictures it draws).

Font atlases (images at least 512 wide and 10 times as wide as tall) are left to the text redraw while it has a twin
for them.

### The world copy (`#15`)

The game draws the world into a full-size image and then copies it 1:1 into the frame with `#15` before drawing the UI
on top. A `#15` draw that copies 1:1 into a target of at least 1280x720 that is not the swapchain takes the world twin
instead, which runs the edge filters. The UI is drawn afterwards and is not touched.

- **Edge AA** (`edge_aa`): smoothing along long straight edges only. A structure tensor of colour gradients over the
  5x5 around each pixel gives the edge direction and how coherent it is; the pixel is averaged along the edge, never
  across it. The staircase of an edge is averaged out while the edge stays sharp; texture detail is rarely coherent
  enough to be touched.
- **Energy weighting** (`edge_aa_energy`): the tensor's samples are weighted by their own gradient energy, so a strong
  edge outweighs the grain of a texture next to it (such as a lawn).
- **Depth edges** (`edge_depth`): object outlines found from the world's depth image, smoothed along the outline. The
  layer copies the world pass's depth attachment into its own image after the pass; the world twin reads that copy
  through an extra descriptor set. Without a copy the world copy falls back to edge AA alone.
- **Creases** (`edge_crease`): lines where two flat surfaces meet without a depth step (a wall's top and face, a wall's
  foot on the floor), found from the second difference of the depth and smoothed the same way. Rough depth such as the
  terrain, and lines close to horizontal or vertical, are left alone.
- **Seam blend** and **hole fill**: the world copy's half of `seam_blend` and `hole_fill` above. Where a right-end mark
  meets a left-end mark in a row, the pixels move towards each other as one bilinear filter over both pieces would
  move them. A pixel or pair of pixels enclosed by nearer, marked neighbours takes their mean. The world twin then
  restores the marks to an alpha of 1, so nothing else sees them. (Where the world copy has no world twin, see
  `edge_skip_1x` below, they stay in the alpha: at most 2 of 255 levels in a copy that blends.)

`edge_depth` needs `edge_aa`; `edge_crease`, seam blend and hole fill need `edge_depth`. The rest of this list does not
change the image beyond the rounding named, only the work it takes:

- **Depth flags pass** (`crease_flags`): a compute pass after each depth copy (`spvpatch::DepthFlagsModule`) stores per
  texel whether it is a depth step, a kink or a crease texel. The world copy reads those flags instead of working them
  out from the depth per pixel.
- **Products pass** (`edge_aa_prepass`): a compute pass (`spvpatch::EdgeProductsModule`) stores edge AA's gradient
  products per texel in a 16-bit image, weighted by their energy, instead of 25 gradient computations per pixel. The
  world copy sums them with 9 linear samples, and takes the samples along the edge with a linear sampler too (one read
  instead of four), only where the pixel changes. At most 2 of 255 levels from the unabridged filter.
- **Mask pass** (`crease_mask`): a compute pass after the flag pass (`spvpatch::CreaseMaskModule`) stores each pixel's
  blur branch, weight and direction in a 16-bit image, so the world copy runs a blur only where its weight is above
  zero.
- **Tiles** (`pass_tiles`): the flag and mask passes load each 8x8 group's texels once into group-shared memory. The
  mask pass keeps its flags there as rows of bits, 24 numbers in all, and sums by counting bits.
- **Deferred copy** (`edge_defer_copy`): the depth copy and its passes are recorded as late as possible, and dropped
  when the same world pass begins again first (with a pie menu open the game draws the world pass twice per frame).
- **Off skip** (`edge_off_skip`): while the filters are off (Ctrl+F11 or `enabled=0`) the depth copy and its passes are
  not recorded at all.
- **First frames**: a lot's first frames have no depth copy yet. For up to 30 world copies in a row they keep the game's
  own pipeline, as working everything out per pixel there costs several times the passes. Without a depth copy for
  longer than that, edge AA runs that way.
- **1x skip** (`edge_skip_1x`): where the game's UI text is measured at 1x (a 1080-line screen), the world copy keeps
  the game's own pipeline. The filters' reach is made for the game's 2x and 3x and would blur 1x art. While no scale
  has been measured yet the filters run.

Details: `rl_edge.h` (recording) and `spvpatch.h` (the shaders).

### UI text (`text_redraw`, `text_redraw_simoleon`)

The game's fonts are bitmaps: Comic Sans MS prerendered at fixed sizes in `UIGraphics\UIGraphics.far`
(`Fonts\variablesans_NN.ffn`). At load the game packs each font's glyphs into a wide atlas texture.

When the game uploads an image that could be a font atlas (at least 384 wide, at most 256 tall, at least 4:1), the
layer matches its glyphs against the `.ffn` files in the game's `UIGraphics.far`. For a matched atlas it builds a twin
per UI scale (1.25x to 8x, measured per draw from the vertex positions; whole or fractional): each glyph is rendered
again with GDI+ from the TrueType outline at that scale, in place of the scaled bitmap. Glyphs that differ too much
from the outline, or have no Unicode code, are scaled up smoothly instead. Magnified text draws then read the twin
through the game's own pipeline. The twin's upload is recorded right after the game's own, so a draw may read it as
soon as it may read the atlas: while the save dialog of a lot without a family is open, the game uploads a new atlas
every frame. The redraw is in `textredraw.h`; the twins are managed in `rl_text.h`.

The outline font is Comic Sans MS if it is installed (checked by name and by its metrics, since Wine can let another
font answer to a name). Otherwise it is Comic Relief (`fonts\ComicRelief-Regular.ttf`, SIL Open Font License), built
into `reticulayer.dll` as a resource and loaded privately from memory; the log line of each redrawn atlas names the
font. Comic Relief has the metrics of Comic Sans MS, but some of its letters differ a little. So in a font whose letters
fit well as a whole, a glyph may miss by 1.5 times `text_redraw_gate`, and the period and the colon are always drawn.
Ink that would reach past the glyph's cell, which the game would cut off, is squeezed into it (the `t` is 8% taller than
in the bitmaps). `text_redraw_simoleon` draws the game's Simoleon sign (the font's `$`), which neither font has, from an
outline in `textredraw.h`.

### UI pictures (`ui_redraw`)

Key `ui_redraw`; `ui_redraw=0` turns it off. No file of the game is changed, and none of its pictures are shipped: the
layer replaces a picture only in graphics memory, while the game runs.

1. **Shapes.** `uipictures.txt` describes each known picture as outlines, like a vector drawing, without any colours,
   plus the hash of the game file it was made for.
2. **Recognize.** When the game uploads an image that has the size of a known picture, the layer compares its texels
   with the picture in the game's files. If they do not match, the image is left alone.
3. **Draw.** The layer draws the shapes at the UI scale (3x at 4K, for example) and takes their colours from the
   uploaded image. The result goes into a second, larger texture, the twin; the game's own texture stays as it is.
4. **Swap.** When the game draws the picture magnified, the layer binds a copy of the descriptor set that points to the
   twin. The game's shader, position and size stay the same, so only the sharpness changes.

The rest of this section has the details. The code is in `picredraw.h` (recognizing and drawing) and `rl_text.h` (the
twins, shared with the UI text above).

451 pictures are drawn again this way, and the speech bubbles with the symbols in them (below):

- the control panel in live mode: its buttons, the six tabs and the mood tab, the frame, the arm, the mood bars and the
  panel's background `PanelBack` (33);
- what the live mode panels show (49): the 19 interests, the sort buttons, the symbols of the 22 careers and of fame,
  the smileys and hearts, the skill, interest, relationship, job, fame and house bars, and the red cross of the action
  queue;
- the control panel in the other modes (48): the arms of Buy, Build, Camera and Options, the thin lines between the
  panel's parts, the build tools with undo and redo, the terrain, pool, water and roof tools and the empty frame around
  a roof pattern, the options symbols with the check box, the round choice button and the slider, and the two scroll
  arrows;
- the Buy catalog (104): the symbols of its categories (26), of the groups inside them (51), the round back buttons
  (25), and the frame behind each icon of the Buy and Build catalogs (2: with four states, whose dark blue corners the
  game makes transparent, and with one state, whose corners stay dark blue);
- the camera and the album (18): the frame sizes, the qualities, the album button, the round choice buttons and the
  album page's buttons;
- the family and Create-a-Sim screens (23): the buttons, the lit personality bars, the bar of points left, and the unlit
  bars, which are part of the background `CreateACharBack`;
- the rest of the control panel and the lots (26): the rotate and zoom diamonds (8), the 13 triangles that mark
  community lots, the arrow of the tutorial, the marker of the current house, the head of the personality tab, the
  no-vacancy sign and the red crosshair;
- the neighborhood screens: the round buttons of the bar with the versions of Downtown, Vacation Island, Studio Town and
  Magic Town, the 13 filter buttons, the arrows, the internet button, the picture of the number 1, the five bars
  behind the buttons, the logo in English, German, French and Spanish, and the Vacation Island badge that pulses over a
  house (42);
- the Vacation Island logo in message boxes (1);
- the other pictures in message boxes and help texts (100): the large symbols of the 22 careers and of fame (2), the
  options (18), the build tools (9), four of the neighborhood and of the game's end, and 67 that belong to objects: the
  help system (34), the tutorial with its five logos (26), the phone (2), the hotel (1), Studio Town (1), Magic Town
  (1) and the neighborhood's help (2);
- the parts that message boxes and lists are made of (7): the button `WinBtn`, the check box `WinChk`, the scroll bar
  `WinScrol`, the close box, the family list's scroll bar, the neighborhood's large button and the slanted OK button.

The pictures of objects are not in `UIGraphics.far`: each is a `BMP_` chunk (a whole BMP file) in the object's `.iff`
file. The layer reads the seven files it needs from `GameData\Objects\Objects.far`, `ExpansionShared.far`,
`ExpansionPack4.far` and `ExpansionPack6.far` and takes the chunks whose hash is known; `uipictures.txt` calls them
`<file>.iff\<number>.bmp` (the five languages of the tutorial's logo share a number). Copies of the same picture in
other objects are found too, as an upload is compared by its colours; so are the three pictures of the interface that
equal another one (the plus sign of the rooms and the two house bars).

`uipictures.txt` holds the shapes as paths in texels (its first lines explain how they are written), without colours:
each shape's colour is solved from the picture itself (least squares, so that the drawing averaged per texel gives the
picture), which also gives every button state its own. For the shaded parts (`PanelBack`, the bars, and the piece of the
bar that each of its buttons contains) only the outline is a shape: the shading is the picture itself, smoothly
enlarged, with its dithering averaged out along the row. The Vacation Island logo keeps the soft shading inside its
shapes the same way, each shape from its own texels. 86 pictures (`#` in their shapes) get a thin edge half a texel
wide: in the originals the outermost texels are blended with the panel the picture was painted on, which reads as a dark
outline on anything lighter, most visibly around disabled buttons.

To change a shape, edit its numbers in that file and build. `build.bat` runs `tools\packpics.ps1`, which packs the file
(1.6 MB) into `out\uipictures.bin` (280 KB): it writes the points of the lines and curves as one to four letters per
number, each the change of the step from one point to the next, in 1/100 texel, which loses nothing, and deflates the
result. (A path with finer points stays in plain numbers; the layer reads both forms.) `reticulayer.rc` puts the packed
file into `reticulayer.dll` as the resource `UI_PICTURES`. The layer unpacks it once, when it starts (`Inflate` and
`Pics` in `picredraw.h`); with `ui_redraw=0` it never does. If the resource is missing or damaged, no picture is
redrawn, and the log's `filter override` line says `UI redraw FAILED`.

The logo's letters have no shapes of their own (only the English ™ has): the game's setup screens (`Other\setup.bmp`
and its language versions in the same archive) show it ten times as large, so the layer reads the letters' outlines from
there (the mostly white areas ringed in red) and places them as in the small picture. The tutorial's logos do the same.
If that file is missing or changed, the logo keeps the upscale filter.

When the game uploads an image with the size of such a picture, the layer compares it with the BMP in the game's
files. Only if that file is the one the shapes were made for, and the image shows it (each colour within 8 of
255), does the image get a twin with the drawing; draws read it as text draws read theirs: with the game's own shader,
so neither the upscale filter nor the sharpening runs on a redrawn picture (only in frames drawn before its twin is
ready; the summary counts such draws). Anything else (other pictures, changed graphics) keeps the upscale filter, and
the log says once per size how a picture that nearly fits differed (other images of such a size are told by one row).
The game draws a button in three parts and stretches the middle one, a single column of texels, to the length of the
text: such a part, stretched along one axis, reads the twin that the picture's even parts read.

Of `CreateACharBack` (800x600, `+` before its shapes) only the unlit bars are drawn again, each group on a patch of the
flat colour around it. Its twin is transparent everywhere else: the layer draws the picture through the upscale filter
as before, then once more from the twin. That needs a pipeline that blends premultiplied alpha, which is how the game
draws it; with any other the picture keeps the filter.

Pipelines that blend straight alpha are left out, since the twin is premultiplied. Some bars are as wide as a font
atlas: a known picture is never taken for text (a changed bar gets the log line of an atlas without a font instead).

The speech, thought and scream bubble and the red cross over a symbol ("not") are done the same way, each at the closest
and the middle zoom (8 pictures). They come from `GameData\Sprites.iff` (sprites 100 to 103, checked by hash), are drawn
on the lot with `#23`, and get their twin at the scale measured there. Their uploads may be padded with empty rows up to
a square. `#23` then multiplies red and blue by 263/255 and green by 259/255, since the game uploads sprites with
colours cut to 5 and 6 bits. The world copy's edge smoothing still runs over the bubbles.

The symbols inside the bubbles, and those that float over a Sim without a bubble, are sprites of the same file (336
pictures: each symbol for two zoom levels, some in several colours or steps). Three things differ from the other
pictures, all marked at the start of their shapes:

- `%`: the sprite is a symbol painted on the bubble's white. It is drawn on white, and what is left white becomes
  transparent, so that the bubble under it shows its own smooth white.
- `=s-n`: the shapes of another sprite, in this one's own colours (the same symbol in another colour).
- `@s-n a x y`: the drawing for the closer zoom, made smaller, for the farther zoom. The small sprites are the same
  symbols with fewer texels, too few to draw from.

The game may upload a symbol with its light colours as transparency, so an upload is compared as it looks on white,
within 12 of 255 per channel. Frames equal to another sprite's need no entry of their own.

Reading the files takes about 0.2 seconds, once, when the first such image is uploaded. Drawing a picture takes up to
0.4 seconds at 3x (the sheet with the large career symbols; most take under 0.1), once per picture and scale. The game
loads some 290 of them in one go before the neighborhood appears; drawn there one after the other they took 7 seconds,
in which the game answered no window message. So the first picture at a scale has all those of the folders `cpanel`,
`NghUI` and `Shared` (`pr::AtStart`) drawn ahead by the threads of the catalog icons (next section). The game cuts the
files' colours to 5, 6 and 5 bits; that first picture shows it (`pr::Cut`), and the others are cut alike. Such a drawing
is used only if the upload has exactly the texels it was made from; otherwise, or if it is not finished yet, the picture
is drawn at its upload.

Not redrawn: photos and painted scenes (the trolley bus, the limousine, the aquarium, the faces, the map and others; the
catalog's objects have a way of their own, next section), the frames of message boxes (soft already), `UniversalBack`
(the upscale filter already shows it smooth, as its edges are soft) and the Japanese logo (no large version of it
exists). Of `Sprites.iff`: the sprites that no object uses (104 to 123, 301, 500 to 507, 624 to 626, 628, 629, 632, 901,
902), the developers' red text labels (600 to 614, 620 to 623, 627) and the pizza (619).

### Catalog icons (`ui_redraw`)

The objects in the Buy and Build catalogs are shown by icons of 37x37 texels, twice side by side in one `BMP_` chunk of
74x37 (normal and highlighted). Nearly all are the object's own pictures of the closest zoom, shrunk until the larger
side is 37 texels. Those pictures are in the same file, so the layer builds the icon again from them and shrinks them
less: to 111 pixels at 3x. Nothing is invented and no picture is shipped. The code is in `catalog.h`.

1. **Recognize.** `caticons.h` lists 1,132 icons: 839 of the Buy catalog, 229 of Build mode, and the base game's 29
   floors, 30 wallpapers, plain wall and four fences. A line has the icon's file, a signature (the mean red and blue of
   its quarters), which pictures make it (direction, state, and sprites left out or added where the icon differs from
   the plain object), and where they lie. An uploaded 74x37 image whose signature is near is compared with the icon in
   the game's file; each colour must be within 8 of 255.
2. **Put together.** The object's sprites are drawn over each other at full size as in the game, by the depth stored
   with each pixel, and averaged down to the UI scale. Walls and fences are the front view of `walls.iff`, a fence cut
   out by the mask that the game keeps next to it.
3. **Fit to the icon.** The background and the shadow come from the icon, enlarged with EASU on the CPU. The
   difference between the shrunk object and the icon, averaged over 3x3 texels, corrects the colours. Where the two
   differ a lot (an effect or a part that the pictures do not have), the enlarged icon stays. The highlighted half gets
   its own contrast, measured on the object's texels. For 19 icons that show an older look of their object or another
   state of it (`o` in the list), the object is drawn over the plain background instead.
4. **Swap.** The result becomes the image's twin and is drawn as the other pictures' twins are, without the filter.

Icons of downloaded objects and of the mod The Sims: Seasons are not in the list. For an unknown 74x37 image the layer
reads the `.iff` and `.far` files under `GameData\UserObjects`, `Downloads` and every `ExpansionPack<n>` folder with n
of 8 (Seasons) or more, so also those of packs yet to come, once per session and looks for the icon there. It tries
the usual way (direction 16, else 4, as for beds; the whole object, centred, each state, shifts of up to one texel) and
uses the result only if it matches the icon: a mean difference below 12 of 255 and no 5x5 patch off by 30 or more. Tried
on the 122 icons that the game's own `Downloads` folder has, 67 pass; the others would be enlarged (below). Of the 231 icons
of Seasons, 200 pass. Of the others, 20 belong to things that no catalog sells, 10 to objects whose pictures are hardly
larger than the icon, and one (a wicker basket) differs too much. Seasons' badges on the icons are separate pictures
drawn over them, so they do not get in the way.

All of this runs on up to four threads of its own, below normal priority, which exist only while there is work: about 5
ms per icon at 3x, about 35 ms for a page of 20. Until an icon is ready, the filter draws it. Those files are read one
at a time by one of the threads while no other icon waits, and trying the usual way takes about 25 ms per icon.
`ct::Prepare` starts both when the game uploads the first picture of its interface, long before a catalog opens (about 9
s in the background with Seasons), and keeps only how each icon is drawn, not the drawing (100 KB at 3x). So a page of
20 of those icons takes about as long as one of the listed icons, instead of 0.3 to 0.7 s. A drawing is kept by the
icon's content and scale, so opening a catalog again, or a new image of the same icon, does not draw it again; above 32
MB (about 340 icons at 3x) those not shown for longest are dropped. An icon that cannot be drawn is tried once.

An icon without a larger picture (such as that of Unleashed's red pet bowl, 34x22 pixels at the closest zoom) is enlarged
instead, by `Sharpen` in `catalog.h`. It starts from the filter's own enlargement (EASU) and takes 4 small steps per unit
of scale (12 at 3x). Each step smooths along the edges and makes them steeper across. A pixel stays between the colours of
the four texels around it, so there are no halos, and after each step the picture is corrected so that it gives the icon
when shrunk again. Where the edges run all ways (leaves, a rough surface), the filter's look stays, as sharpening makes
such a surface look painted. This takes about 25 ms per icon at 3x and adds no detail: it only cleans the edges.

Not in the list: 42 Buy icons (most belong to small objects whose pictures are no larger than the icon), three
wallpapers without a matching picture, and what no catalog sells (gifts, awards, souvenirs, magic charms). The icons of
the expansion packs' floors and wallpapers are not `BMP_` chunks: the game draws them itself.

### Round menu boxes (`ui_redraw`)

The blue boxes of the round menu (the one that opens at a click on an object or a Sim) are no pictures. The game draws
each as nine plain rectangles in one draw of 54 vertices, with `#05` / `#04` and no blending: a middle, and two strips
one unit thick along each side, the outer ones shorter. That leaves stairs of 5, 3, 2, 1 and 1 units at each corner. The
layer (`rl_box.h`) draws one shape instead:

1. **Recognize.** Only a draw of 54 vertices of one opaque colour that are exactly these nine rectangles, for a box at
   whole units and at least 15 units wide and high, is replaced; any other draw stays the game's.
2. **Draw.** The sides stay on the pixels that the game's rectangles cover. The corners are a circle of 7.5 units, the
   one that fits the stairs best, with 12 segments per corner and a soft edge one screen pixel wide. The shape is drawn
   by the game's shaders, through a twin of the game's pipeline that blends. The target's alpha gets the larger value,
   so that an opaque target stays at 255 (values just below it are marks in the world image, see `seam_blend`).
3. **Keep.** The vertices lie in a buffer of the layer's own with room for 256 boxes (1.8 MB). A box that is drawn again
   uses the same ones; a place is used for another box once no frame has drawn it for 120 frames. Without a free place
   the game's own box is drawn.

At 1x and with the filters off (Ctrl+F11) the game's own box is drawn. `reticulayer_summary.txt` counts both kinds.

### Mouse cursors (`ui_redraw`)

The game's 51 mouse cursors are files in `UIGraphics\Shared\cursors`: 32x32, black, white and transparent. The game
loads them with `LoadCursorFromFileA` and Windows shows them, so they never pass through Vulkan and the layer cannot
redraw them. The proxy does: it hooks that function in the game's import table. Windows enlarges a cursor to the
system's cursor size (48x48 at a display scale of 150 %) by repeating some rows and columns of texels. The hook lets
Windows load the file, asks for the size it got, and returns a cursor of the same size drawn from shapes, with the
file's hot spot scaled along.

- `proxy\cursorart.h` holds the shapes, drawn by hand: 47 drawings for 50 files (three files are copies of another),
  each with the hash of its file. `proxy\cursors.h` explains how they are written, and draws them with 8x8 samples per
  pixel. Black, white and the edge between them and the background only; the originals' chequered shades become grey.
- The original stays: for a file with another hash (a mod's cursor), at 32x32 (a display scale of 100 %, where the
  original is exact), if anything fails, and for `edit.cur`, the text cursor, which inverts what is under it: a cursor
  with smooth edges cannot do that.
- Ctrl+F11 does not switch the cursors, since the game loads them once. `ui_redraw=0` and `enabled=0` do, at the next
  start.
- `reticulayer_proxy.log` says at start whether the hook is set. How many cursors were drawn, and at what size, follows
  only if the game unloads the proxy when it ends, which it normally does not.

### UI panels (`panel_scale`)

Some UI elements (tooltips, dialogs, the clock and needs panels, the event inset) are drawn into small render targets at
1x and then shown magnified. For every framebuffer smaller than 1280x720 that is not a swapchain image, the layer makes
a twin at the UI scale, redirects the game's render passes into it (with viewports, scissors and clears scaled) and
makes the draws that show it read the twin. The UI scale is the one measured on text drawn into a full-size target;
before any text is measured, the swapchain height divided by 720 when that is whole. When the measured scale changes,
the twins at another scale are made again; one that was drawn stays readable until a pass has drawn into its successor,
and one whose framebuffer is gone stays for good: the game draws the neighbourhood's house pictures once, destroys their
framebuffers a few frames later and shows the pictures from then on. When the game destroys a panel, its twin is freed
with it: the game may destroy an image only once the GPU has finished the work that uses it. Nothing waits longer, as
the first-launch expansion import remakes its panels thousands of times while it shows few frames. When the game reads a
panel back (a copy to a buffer or another image, or a blit from it: the lot and Sim pictures it saves into the user
data), the twin is first scaled into the game image (nearest, so the magenta colour key is not blended), so the saved
picture shows what was drawn. For that, small colour targets the game can read back get the transfer-destination usage
too. Details: `rl_panel.h`.

Unlike every other feature, `panel_scale` is not switched by Ctrl+F11; only `panel_scale=0` or `enabled=0` turn it off.

### 1920x1080 at 1.5x

Key `res_1080_15x`, applied by the proxy. The game works with two whole numbers (1.10.7: window setup at VA 0x6F21A0):

1. The layout: the selected mode's size divided by its height / 600, rounded down (at least 1). 3840x2160 (3), 2560x1440
   (2) and 1280x720 (1) all give a layout of 1280x720; 1920x1080 (1) gives 1920x1080.
2. The drawing scale, in fullscreen: the screen's size divided by the layout's (the smaller of width and height),
   rounded up. The game draws into a picture of the layout times this number (VA 0x6FA6F0) and then fits it to the
   screen (VA 0x6F9F70), shrinking it where the division was not even.

So 1920x1080 on a 1080-line screen draws everything at 1x, while a 1280x720 mode on the same screen would be drawn at 2x
(1080 / 720 = 1.5, rounded up; 2560x1440) and shown at 1.5x. The game does not offer that mode there: its list (VA
0x6EFB20) holds the screen's own size and the heights 1080, 768 and 600 below it. With `res_1080_15x`, the proxy gives
the game's 1920x1080 mode the size 1280x720 to get just that. The settings list still shows and saves 1920x1080.

In a window, the drawing scale is the mode's size divided by the layout's instead, so there the 1920x1080 setting gives
a 1280x720 window at 1x (read from the code, not tried).

No game code is changed for this. The game's window setup (VA 0x6F21A0 in 1.10.7) builds its list of modes with
`EnumDisplayMonitors`, whose callback gets the object that holds the list, and then reads the chosen mode's size from
that list; everything else, the settings page included, goes by the modes' names. The proxy hooks `EnumDisplayMonitors`
in the game's import table, and when the call returns it writes 1280x720 into the list's 1920x1080 entries. The list is
found by what it holds, not at a fixed offset: a pair of pointers in the object that spans the monitors, and in each
monitor a pair that spans its modes (1Ch bytes each: the name as a `std::string`, then width and height as 16-bit
numbers). Every mode's name must begin with its own size (`1024x768 (4:3)`), else nothing is written. So an update that
compiles this code differently or moves the list keeps the feature; one that changes the mode entry itself, or the
names, turns it off (the log says so).

The other changes to the game (`native_res`'s fallback, `fast_sprites` and `smooth_sims`) do patch its code
or, for `smooth_sims`, its class tables. The Steam release's
`Sims.exe` is wrapped by Steam's DRM (a `.bind` section) and its code is decrypted only just before the game starts, so
the proxy hooks `EnumDisplayDevicesA` and `EnumDisplaySettingsA` in its import table and patches at the first call of
either (see [Finding the game's code](#finding-the-games-code)).

The EA app's `Sims.exe` has EA's copy protection instead (an `.ooa` section), which also decrypts the code at start.
Its header lists only the protection's own DLL as imports: the protection loads the game's DLLs and fills the game's
import table itself. That table is still in `.rdata`, so where the header's import list has no entry, the proxy looks
the function up there (by the DLL's and the function's name) and hooks the slot only if the protection has already
filled it in (else the protection would overwrite the hook). The protection loads `USER32.dll` before `MSVFW32.dll`.
`reticulayer_proxy.log` says for each of the three whether it was applied. Its second line identifies the `Sims.exe`
(link time stamp, image size, file size, DRM wrapper, and `EA copy protection: yes` for the EA app's build), for
reports after a game update.

### The screen's resolution at first start

Key `native_res`, applied by the proxy. The game saves its resolution as the mode's name (`3840x2160 (16:9)`) in
`UserData\Options.iff`. With none saved (first start: the template `Options.iff` holds none) it takes the name
`1024x768 (4:3)` from its `.rdata`, and it uses that name again as the fallback when the saved name is not in the
monitor's mode list (the window setup and the graphics page then store the fallback). The game builds that list from
the monitor's size: its largest entry is the full width by the height (at most 3/4 of the width), named
`%dx%d (%d:%d)` with the aspect in ninths (12 ninths shown as `4:3`).

1. At start, before the game's own code runs, the proxy blanks that name in `.rdata` (found by its bytes, exactly
   once). Steam's DRM wrapper leaves `.rdata` unencrypted, and SimsModLoader hashes only `.text`. No saved name is now
   the empty name, which matches no mode; a saved `1024x768 (4:3)` still matches and is used.
2. At the game's first display call, the fallback function's `push` of that name gets the proxy's own name instead:
   the primary monitor's largest mode by the game's rule (its size read system-DPI-aware, as the game reads it). The
   window setup finds it in the list, uses it and stores it, so the graphics page shows it and `Options.iff` saves it;
   at 1920x1080, `res_1080_15x` applies to it as to a chosen 1920x1080.

So a chosen resolution, 1024x768 included, stays; with none saved the game runs at the screen's own mode; a saved
name no longer in the list (another monitor) and the options' reset now give the screen's mode instead of 1024x768.
Without step 2 (not found) the game takes the monitor's full size without storing it, its own path when no name
matches; so does a game on another monitor than the primary one (the `monitor` command-line option). An
`Options.iff` that already holds `1024x768 (4:3)` keeps it: that looks like a choice.

### Finding the game's code

`fast_sprites`, `smooth_sims` and `native_res` find every place they change or rely on by its bytes in `Sims.exe`'s
code (its `.text` section; `native_res`'s name: `.rdata`), not at a fixed address, so they survive an update that only
moves the code. Only the bytes the loader or the linker sets (absolute addresses, call and jump targets) may differ; the
rest must match exactly, including the struct and stack offsets the proxy's code relies on. Each pattern must be found
exactly once, otherwise that patch is left out and the log says why. On top of that:

- `fast_sprites`: the whole conversion (every offset `FastPix` reads, the pixel arithmetic, and that it writes only the
  output), the whole colour-key test and the thunk that calls it, and exactly one call of the conversion in all the
  code, followed by the caller popping the arguments (as `FastPix` needs).
- `smooth_sims`: the pose and draw functions of both animator classes, eight more places for the functions
  and offsets relied on, and in `.rdata` the one class table each that holds those functions at their slots.
- `native_res`: the name `1024x768 (4:3)` with its ending zero in `.rdata`, and the whole fallback function (a
  `push` of exactly that name's address, the call that makes the text, the return) in `.text`.

The search takes about 17 ms, once, at the game's first display call. In `Sims.exe` 1.10.7 the places of `fast_sprites`
are at VA 0x679C30, 0x67A7F0, 0x7396B0 and 0x406070; the search does not depend on the image's base address.
`native_res`'s patterns match once each, at VA 0x97EDAC and 0x4325E0. The builds tried so far: see [Tested game
versions](#tested-game-versions). The test harness (`ratest.exe`) places the patterns in made-up code: found where
placed, and refused with each rule broken once.

## Tested game versions

Everything that relies on the game's own executable, and the `Sims.exe` builds it was tested on. A build is named by
the values the proxy writes as the second line of `reticulayer_proxy.log`, plus the file version and hash:

| Build | File version | PE time stamp | Image size | File size (bytes) | Steam DRM wrapper | SHA-256 of `Sims.exe` |
|---|---|---|---|---|---|---|
| A | 1.10.7 (Steam) | 0x67E72E1B | 0x702000 | 7 125 288 | yes | `B7C8765ED2383CBDA8C047694D54A21D97895C8DAE57DCC87716CA6E78B342E3` |
| B | 1.10.7 (EA app, EA copy protection) | 0x67E72D66 | 0xAA3000 | 10 902 352 | no | `A2182AC86E1718A79BB01F08206C7F0913C8E678CF69008DDDA6BB7DC831A7A9` |

| Part | Relies on | Build A | Build B |
|---|---|---|---|
| `res_1080_15x` (proxy) | the import `EnumDisplayMonitors` and the mode list its callback fills | tested | tested |
| `fast_sprites` (proxy) | the sprite conversion, the colour-key test and its thunk (`.text`) | tested | tested |
| `native_res` (proxy) | the default mode name (`.rdata`) and the fallback that gives it (`.text`) | tested | tested |
| `smooth_sims` (proxy) | two animator classes, the skeleton and the tick clock (`.text`, `.rdata`) | tested | tested |
| SimsModLoader call (proxy) | a `ret` byte in `.text`, the `winmm` import `timeGetTime` | tested | not tested |
| mouse cursors (proxy) | the import `LoadCursorFromFileA` and the cursor files (by hash) | tested | not tested |
| shader recognition (layer) | the 33 SPIR-V modules in `Sims.exe` (`known_shaders.h`) | tested | tested |

On build B the patches' import hooks are found through the game's original import table (EA's copy protection fills
the table late).

Under Wine / Proton the same `Sims.exe` runs; the table holds for it as far as the proxy's log shows the same lines.
A newly tested build gets its own row in the first table and its own column in the second; a part that is not found
on it writes why to `reticulayer_proxy.log` (proxy) or `reticulayer.log` (layer) and is left out.

## SimsModLoader (other mods)

[SimsModLoader](https://github.com/SimReMods/SimsModLoader) is a mod loader for The Sims 1: a `winmm.dll` in the game
folder that loads every DLL in `mods\` exporting `SimsMod_Init`. Mods such as Visit Lots, 4 Stories, Eyedropper and The
Sims: Seasons (which ships the loader) are built on it. Reticulayer runs next to it, and its mods load too.

The loader hashes the game's code at the game's first `winmm` call, found by its return address in the game's code. If
the code was changed, it loads no mod, shows a message and never checks again in that run. `fast_sprites` and
`native_res` change the game's code, so just before patching, the proxy calls the game's imported `timeGetTime` once,
returning through a `ret` byte in the game's code: the loader checks the code unpatched, then the patches go in. Without
the loader, or once it has checked, the call does nothing more. Checked in the game (loader 1.4.7 with the
mods of The Sims: Seasons): the hash matches, every mod loads, the patch is applied. The proxy and SimsModLoader use
different DLL names (`msvfw32.dll` or `version.dll`, and `winmm.dll`), so both can be installed.

## Three swapchain images

Always on, applied by the layer (no key). The game asks for 2 swapchain images (FIFO), so its CPU work and the GPU run
one after the other; once both together take longer than one refresh, every frame waits for a second vblank, and far and
middle zoom on a lot at 4K run at 30 fps. Before it creates its swapchain, the game reads the surface's capabilities,
raises its count to their `minImageCount` and caps it at `maxImageCount` (standard Vulkan practice), and makes one
colour+depth framebuffer per image it gets. The layer reports a `minImageCount` of at least 3 from
`vkGetPhysicalDeviceSurfaceCapabilitiesKHR`, so the game asks for 3 images itself and makes a framebuffer for each.
Nothing in `Sims.exe` changes, so a game update that keeps this standard step keeps the feature. A surface whose
`maxImageCount` is 1 or 2 is left alone. (Raising the count only in `vkCreateSwapchainKHR` is not enough: the game then
has no framebuffer for the third image and crashes.) `reticulayer.log` says once what the surface reported and what the
game was given, or, if the game made a swapchain without asking for the surface's capabilities this way, that it was not
applied. Measured at 4K with vsync, paused, on the Charming lot: far, middle and closest zoom 60 fps, against 30-60, 30
and 30 with 2 images. It costs up to one frame more latency and one more swapchain image.

## Faster sprite conversion (`fast_sprites`)

Key `fast_sprites`, applied by the proxy at the game's first display call (with `res_1080_15x`, after SimsModLoader's
check); `fast_sprites=0` turns it off. A zoom level change converts every sprite of the new level: each pixel is a
palette index and an alpha byte, which the game turns into premultiplied 32-bit colour at 5-6-5 precision (in `Sims.exe`
1.10.7 at VA 0x679C30), with a virtual call per pixel to a colour-key test (magenta at full alpha is left out). Measured
in Magic Town, that conversion was about 55 % of a 0.66-0.85 s level-change pause, file reading about 2 %. The proxy
points the function's one call (VA 0x67A7F0) at its own `FastPix`, which gives the same bytes: the colour-key test
inline when the sprite uses the game's own (thunk VA 0x406070 calling VA 0x7396B0); any other test goes to the game's
conversion. Pixels with full alpha (above 0xF8) or none (below 2) come from a 256-entry table per sprite. The call, the
conversion, the thunk and the test are found by their bytes first (see [Finding the game's
code](#finding-the-games-code)); otherwise the proxy leaves the game alone and logs why. The search pins the
conversion's code, not the data it reads (palette and pixels as the game stores them). So the first 64 sprites with the
colour-key test and the first 64 without it also go through the game's own conversion, into a copy, and every pixel is
compared (once; 11 ms for 64 sprites in game). If one differs, that sprite gets the game's bytes, every later sprite
goes to the game's conversion, and the log says so. That checks only the pixel values those sprites hold. The test
harness checks this with a stand-in for the game's conversion that differs in one pixel (`ratest.exe`). The totals
(sprites, pixels, times, differences) go to `reticulayer_proxy.log` only if the game unloads the proxy when it ends,
which it normally does not.

`fast_sprites_check=1` (debug) checks every sprite instead, and times both conversions; every differing sprite gets the
game's bytes. Measured at 4K on the Mayer lot (zooming across all levels):

- 3 884 sprites, 19.3 million pixels: 0 pixels differ; 34 ms against the game's 341 ms.
- Level changes paused 39-71 ms instead of 84-106 ms.

## Smoother Sims (`smooth_sims`)

Key `smooth_sims`, applied by the proxy at the game's first display call; `smooth_sims=0` turns it off. The game poses
each Sim once per tick (42 ms at speed 1, about 24 a second) but draws up to 60 frames a second, each from the last
tick's pose. With the key, every drawn frame shows a pose between the last two ticks (`proxy\smoothsims.h`):

- After an animator's pose function the proxy keeps its bones' positions and rotations and its place in the lot, for the
  last two ticks. The hooks are the pose (+0x50) and draw (+0x78) entries in the class tables of the two animator
  classes: `SAnimator` (Sims, VA 0x991960) and `Animator` (other objects with a skeleton, VA 0x9907D4). An object in a
  hand is placed by the game once per tick; it is blended by the same amount, so that it stays in the hand (seen in the
  game with a book).
- Around the draw function the blend goes into the skeleton, then the tick's own pose is put back. The game skins on the
  CPU at every draw, so it uses the blend; the simulation never sees it, and no tick changes. How far the blend is comes
  from the game's own clock: the milliseconds collected towards the next tick, divided by a tick's length. A second
  timer must be full, too, before the game runs a tick, and after a change of speed it can lag behind the first; the one
  further behind counts. (With the first alone the motion stood still for a frame or two before such a late tick.)
- When a walking or turning animation ends, the game moves the Sim's place and moves the skeleton back in one tick. So
  the top bones are blended by where they are in the lot, not each value on its own.
- Drawn as posed: while paused (the clock goes round but no tick is counted), without two ticks in a row (just placed,
  or not posed every tick), after a jump of more than a tile or a quarter turn, and when something changed the pose
  since the tick.
- Not covered: whatever has no skeleton. Cars are sprites and still move once per tick.

Measured in the game (60 frames a second, key off and on with the same orders): at speed 1, 24 and 60
changes of the picture a second. At speeds 2 and 3 there is about a tick or more per frame, so the picture changes in
every frame without the key too; at speed 2 the steps get more even, at speed 3 there is no visible difference. The game
time is the same with both. A blended draw takes about 5 microseconds; two Sims, three pets and a visitor need 7 of them
per frame. Going through a door and sitting down on a chair, compared step by step with the key off, show no fault;
sitting on a bench and carrying a book show none in the frames looked at. With about a dozen people on a Downtown lot
there are 14 to 18 blended draws per frame, 6 to 8 microseconds each: about 0.1 ms per frame.

The price is that Sims are shown up to one tick (42 ms) late. With `smooth_sims=2`, `reticulayer_proxy.log` gets every
10 seconds how many draws were blended, the time each took, and why the others were not. `ratest.exe` runs the hooks on
a made-up animator.

## Settings

`reticulayer.ini` sits next to `Sims.exe`. Every value a feature uses is built in (the `kDef...` constants in
`rl_config.h`), and in the game every feature runs as built in. The game's `[filter]` section has six keys, each `0` or
`1` (a missing key is `1`), and `verbose_log` (a missing key is `0`; `1`: every line in `reticulayer.log`, see
[Logs](#logs)):

| Key | Read by | Effect of `0` |
|---|---|---|
| `enabled` | the layer, when the game creates its device | the filters start off (Ctrl+F11 still turns them on), and `panel_scale` is off |
| `ui_redraw` | the layer, when the game creates its device; the proxy, at start | the pictures of the control panel, the neighborhood screens and the message boxes go through the upscale filter, the speech bubbles and their symbols through the one of `#23`; the round menu's boxes and the mouse cursors are the game's own |
| `res_1080_15x` | the proxy, at start | the 1920x1080 setting keeps the game's small 1x UI |
| `native_res` | the proxy, at start | with no resolution saved, the game starts at 1024x768 |
| `fast_sprites` | the proxy, at start | the game converts its sprite pixels itself |
| `smooth_sims` | the proxy, at start | Sims and other objects with a skeleton move once per tick |

The four proxy keys and `ui_redraw` (the import that loads the mouse cursors) are the only ones that change the game's
own code or memory. Debug keys, off unless set to a number other than 0 and not in the shipped ini: `gpu_timing` (one
frame's GPU time per draw kind and pass, every 3 s), `frame_stats` (frame rate and frame times once a second) and,
read by the proxy, `smooth_sims=2` (counters, see [Smoother Sims](#smoother-sims-smooth_sims)), `fast_sprites_check`
(every sprite compared with the game's conversion) and `cursor_size` (the mouse cursors drawn at this size, 33 to 256).

Ctrl+F11 (while a game window has the focus) switches every feature below except `panel_scale`, the three swapchain
images, the proxy features and the debug keys. Ctrl+F9 logs the next frame's render passes and draws as `seq` lines.

The test harness reads a `[test]` section instead (see [Tests](#tests)). There each feature has its key, which takes
the feature's full value (shader lists, strengths, fixed values); a missing key falls back to the built-in value, and
`defaults=0` makes missing keys off. The features and what each needs:

| Key | Feature | Needs |
|---|---|---|
| `smooth` | smooth sprite colour | |
| `outline` | smoother sprite outlines | `smooth` |
| `soften` | soft wall edges (includes the outline) | `smooth` |
| `endbias` | wall end depth bias | `outline` |
| `wall_gauss` | Gauss coverage for soft wall edges | `soften`, `fsr` |
| `fsr` | FSR 1 EASU on sprites | `outline` |
| `sprite_sharp` | sharpen after EASU on sprites | `fsr` |
| `fsr_coherence` | EASU coherence gate | `fsr` |
| `fsr_alpha` | EASU alpha on bubbles | `fsr` |
| `corner_alpha` | corner alpha on objects | `outline` |
| `seam_blend` | seam marks and seam blend | `outline`, `edge_depth`, dual-source blending |
| `hole_fill` | hole marks and hole fill | `outline`, `edge_depth`, dual-source blending |
| `sprite_cache` | `#21`, `#22`, `#26` copies per texture | `smooth`, `outline` |
| `picture_cache` | copies of enlarged pictures | `upscale` |
| `upscale` | FSR 1 on magnified 2D draws | |
| `upscale_sharp` | sharpen after EASU | `upscale` |
| `upscale_soft` | edges towards bilinear | `upscale` |
| `upscale_portraits` | the portraits' own setting | `upscale` (its twin is what the draws bind) |
| `upscale_branch` | skip the filter where not magnified | `upscale` |
| `text_redraw` | UI text from the font outline | `upscale` (its twin is what the draws bind) |
| `text_redraw_simoleon` | the Simoleon from its own outline | `text_redraw` |
| `ui_redraw` | known UI pictures, speech bubbles and the round menu's boxes from shapes, catalog icons from the objects' pictures | `text_redraw`; the bubbles also `smooth` for `#23` |
| `panel_scale` | small UI targets at the UI scale | |
| `edge_aa` | edge smoothing on the world copy | |
| `edge_aa_energy` | energy-weighted tensor | `edge_aa` |
| `edge_skip_1x` | world filters off at 1x | `edge_aa` |
| `edge_depth` | depth edges | `edge_aa` |
| `edge_crease` | creases | `edge_depth` |
| `crease_flags` | depth flags pass | `edge_depth` |
| `edge_aa_prepass` | products pass | `edge_depth` |
| `crease_mask` | mask pass | `crease_flags` |
| `pass_tiles` | group-shared tiles in the passes | `edge_depth` |
| `edge_defer_copy` | late depth copy | `edge_depth` |
| `edge_off_skip` | no depth copy while off | `edge_depth` |

Ctrl+F11 works only while at least one of `smooth`, `edge_aa` and `upscale` is on, which in the game they always are.

## Logs

The layer and the proxy write into `%LOCALAPPDATA%\Reticulayer` (under Proton in the game's prefix,
`compatdata/3314060/pfx/drive_c/users/steamuser/AppData/Local/Reticulayer`):

| File | Content |
|---|---|
| `reticulayer.log` | events: instance, device, the settings read, shaders recognised and patched, twins made, the toggles, problems. By default only the setup, its state, the toggles, debug output asked for and every line reporting a problem (`FAILED`, `WARNING`, `NOT `); everything else (each object the game makes, twins, periodic statistics) only with `verbose_log=1` in `[filter]` (the test harness always logs everything). Appended; each session starts with a `==== reticulayer <version> session` line (the version is `git describe` at build time, from `build.bat`), and at the first present a status line says whether all 33 known game shaders were created (or which were not: `WARNING`). |
| `reticulayer_summary.txt` | a table of the draws by shader, sampler and texture size, with counts per feature. Rewritten every 600 frames and at exit. |
| `reticulayer_proxy.log` | what the proxy did. Rewritten at each start. |
| `vulkan_loader.log` | Wine / Proton only: the Vulkan loader's messages. Rewritten at each start, at most 1 MiB. |
| `vulkan-1.dll` | Wine / Proton only: the official Vulkan loader, unpacked from `reticulayer-wine-addon.dll`. Rewritten only when it differs. |
| `VkLayer_reticulayer.json` | the layer manifest, written by the proxy. Rewritten only when it differs. |
| `shader_uNN.spv` | shader modules created in the game's process that are not among the game's 33 known ones. |

## Wine / Proton

Wine prefers its own built-in `msvfw32.dll`, so the proxy only loads with `WINEDLLOVERRIDES="msvfw32=n,b"` (the
game's Steam launch options: `WINEDLLOVERRIDES="msvfw32=n,b;vulkan-1=n,b" %command%`; for the fallback name
`version=n,b`). `vulkan-1=n,b` is for the bundled loader below: without it, Proton 11 (Wine 11) loads its own built-in
`vulkan-1.dll` even when the proxy names our file by its full path (the proxy logs it). No
other DLL can do without the override: of the game's imports, all but `steam_api.dll` are Windows DLLs Wine builds in,
and `steam_api.dll` is the game's own file.
The one DLL the game looks for and does not ship, `ijl15.dll` (it tries `ijl15`, `ijl11`, then its own `ijl10`, the
Intel JPEG Library), is loaded only about 6 s after start, after `vulkan-1.dll` (measured): too late.

Two things stop the normal path under Wine. Wine's own `vulkan-1.dll` loads no Windows layers, and the game runs
elevated, so the official loader ignores `VK_ADD_LAYER_PATH` and finds layers only in the registry. When `ntdll`
exports `wine_get_version`, the proxy therefore also:

- writes `HKLM\SOFTWARE\Khronos\Vulkan\ExplicitLayers`, value `<path of VkLayer_reticulayer.json>` = 0 (`REG_DWORD`,
  32-bit view, in the game's prefix), unless it is already there;
- unpacks the official 32-bit loader from `reticulayer-wine-addon.dll` to `vulkan-1.dll` in the log folder (only when
  that file differs) and loads it by its full path, so that the game's later load of `vulkan-1.dll` gets that module
  instead of Wine's (modules are matched by name, so the file must be called `vulkan-1.dll`);
- logs the Vulkan drivers registered in the prefix, sets `VK_LOADER_DEBUG=error,warn,layer` and copies the loader's
  messages to `vulkan_loader.log`.

`reticulayer-wine-addon.dll` has no code: it carries `vendor\vulkan-loader\vulkan-1.dll`, the Khronos Vulkan loader
1.3.250.0 for 32-bit Windows, unchanged (so its signature still holds), and its licence as resources
(`proxy\reticulayer-wine-addon.rc`).

## Build and test

### Build

`build.bat` compiles everything with MSVC for x86 into `out\`:

- `reticulayer.dll` from `reticulayer.cpp`, with `reticulayer.def` (exports) and `reticulayer.rc` (the font and the
  packed picture shapes);
- `msvfw32.dll` from `proxy\reticulayer_proxy.cpp` and `proxy\version.def` (also works renamed to `version.dll`);
- `ovtest.exe` from `ovtest.cpp`;
- `trtest.exe` from `trtest.cpp`;
- `ratest.exe` from `proxy\ratest.cpp`;
- `reticulayer-wine-addon.dll` from `proxy\reticulayer-wine-addon.rc` (only needed under Wine / Proton).

The two DLLs are the files to install, plus `reticulayer-wine-addon.dll` under Wine / Proton. The DLLs use `/O2 /MT`
with the C runtime from Windows' `ucrtbase.dll`, so nothing has to be installed with them. The script finds the newest
Visual Studio with the C++ x86 tools through `vswhere.exe` and calls its `vcvars32.bat`; run from an x86 developer
command prompt, it uses that one.

The Vulkan headers are the git submodule `vendor\vulkan-headers` (https://github.com/KhronosGroup/Vulkan-Headers, branch
`main`). `build.bat` fetches it if the clone came without it; the source as a zip file from GitHub lacks it. To move to
the newest headers, run `git submodule update --remote vendor/vulkan-headers`, build, test, and commit the new state.
After a pull or checkout that moves the headers, `git submodule update vendor/vulkan-headers` brings the folder up to
date (`build.bat` only fetches it when it is missing).

The layer is one translation unit: `reticulayer.cpp` holds the Vulkan hooks and includes the rest.

| File | Part |
|---|---|
| `rl_layer.h` | the dispatch tables |
| `rl_outdir.h` | the folder for logs (also included by the proxy) |
| `rl_core.h` | logging, the recorded state, names and shared helpers |
| `rl_config.h` | `reticulayer.ini`, the built-in defaults, each feature's state |
| `rl_summary.h` | `reticulayer_summary.txt` |
| `rl_vertex.h` | buffer and memory tracking, vertex reads (the measured scale) |
| `rl_sets.h` | draw-state bookkeeping and shadow descriptor sets |
| `rl_edge.h` | the world copy's edge filters and their passes |
| `rl_text.h` | the font atlas and picture twins |
| `rl_panel.h` | `panel_scale` |
| `rl_spcache.h` | `sprite_cache`, `picture_cache` |
| `rl_box.h` | the round menu's boxes |
| `rl_gputiming.h` | `gpu_timing` |
| `rl_debug.h` | Ctrl+F9 logging and vertex dumps |
| `spvpatch.h` | the SPIR-V patcher and the compute passes |
| `textredraw.h` | the glyph redraw |
| `picredraw.h` | the picture redraw |
| `uipictures.txt` | the pictures' shapes; `tools\packpics.ps1` packs them for the DLL |
| `catalog.h` | the catalog icons |
| `caticons.h` | what each catalog icon is made of |
| `known_shaders.h` | the game's 33 shaders |

The proxy is one too: `proxy\reticulayer_proxy.cpp` includes `smoothsims.h` (`smooth_sims`) and `cursors.h` (the mouse
cursors), which includes `cursorart.h` (their shapes).

### Tests

`test.bat` copies `out\reticulayer.dll` to `out\test-layer\` (never the game's copy) and runs `ovtest.exe` against it
once per setup, writing a fresh `reticulayer.ini` with a `[test]` section before each run. `ovtest` renders with the
game's own shaders on the GPU and compares the pixels with CPU models of the filters, which read the same ini; the
script also checks the layer's log for the expected lines. The setups cover:

- each sprite feature, alone and combined as built in;
- each world filter and each of its passes (the passes must give the same pixels as without them);
- upscale with its options, the portraits and the font atlas rule;
- text redraw candidates and twins (as nearest copies, so the pixels are exact);
- panel scale at whole and fractional scales, with a depth attachment, panels made and destroyed with no present, a
  panel read back, and off;
- the sprite cache (frames read from copies must match the frame drawn with the twin);
- the round menu's boxes at 3x, 1.5x and 1x (the corners against a circle, every other pixel the game's), and draws of
  54 vertices that are no such box;
- the filters off, `defaults=0`, no ini, the shipped `reticulayer.ini`, and the game's `[filter]` reading (feature keys
  ignored, `enabled=0`).

`trtest.exe selftest` then redraws the game's fonts at whole and fractional scales and checks the Simoleon; it needs the
game's `UIGraphics\UIGraphics.far` one folder up and is skipped without it. The same goes for `trtest.exe pictures`,
which finds and redraws every picture of `uipictures.txt` and hands four (one of them a speech bubble, one redrawn only
in parts) to `ovtest` to draw through the layer; it also needs `GameData\Sprites.iff` and the four object archives.
`trtest.exe catalog` draws every icon of `caticons.h` from the game's files, compares it with the icon, and hands one to
`ovtest`; it also checks that icons prepared ahead come out the same. `ratest.exe` runs the proxy's `fast_sprites` check
against a stand-in for the game's conversion, the code search on made-up code, `res_1080_15x` on a made-up mode list,
and `native_res`: its names for a few screen sizes, and both its steps on `ratest.exe` itself (with a small stand-in for
the game's fallback function). It also loads every cursor file of the game through the hook, compares each drawing with
its file, and runs `smooth_sims` on a made-up animator. The run ends with `ALL TESTS PASSED`.

The harness is set apart by environment variables: `RETICULAYER_FORCE=1` activates the layer outside `Sims.exe` and
makes it read `[test]`; with `RETICULAYER_GAME_INI=1` it reads `[filter]` as the game does. The test copy loads through
`test\VkLayer_reticulayer_test.json` as `VK_LAYER_reticulayer_test`.

The game's shaders are not in this repository. When `test\shader_15.spv` is missing, `test.bat` runs `ovtest extract
<Sims.exe> test`, which finds all 33 modules in `Sims.exe` (from `SIMS_EXE`, else `..\Sims.exe`) by their size and hash
in `known_shaders.h` and writes them as `shader_NN.spv`. The modules are stored unencrypted in both the Steam and the EA
app build.
