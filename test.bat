@echo off
rem Runs ovtest.exe against a copy of out\reticulayer.dll in out\test-layer (never the installed game copy).
rem Each test: call :run <mode> "key=value" ... writes the ini's [test] section (defaults=0, enabled=1, then the keys)
rem and runs ovtest in that mode; then :has / :hasr / :hasnot check reticulayer.log (literal, regex, must not have),
rem :sum / :sumr / :sumnot reticulayer_summary.txt, :clean that the log has no FAILED, :applied no NOT applied.
rem A run that must not count, or with other ini lines, writes the ini with :ini (or by hand) and runs %OVT% itself.
setlocal
cd /d "%~dp0"
rem the game's shaders are not in the repository: extracted once from Sims.exe (SIMS_EXE, else the one a folder up)
if not exist out\ovtest.exe (echo Run build.bat first& exit /b 1)
if not defined SIMS_EXE set SIMS_EXE=..\Sims.exe
if not exist test\shader_15.spv out\ovtest.exe extract "%SIMS_EXE%" test || (echo The tests need the game's shaders: set SIMS_EXE to the Sims.exe of The Sims Legacy Collection& exit /b 1)
set M=%~dp0out\test-layer
set INI=%M%\reticulayer.ini
rem the layer writes to %LOCALAPPDATA%\Reticulayer: here a folder of the test's own
set LOCALAPPDATA=%M%
set LOG=%M%\Reticulayer\reticulayer.log
set SUM=%M%\Reticulayer\reticulayer_summary.txt
if not exist "%M%" mkdir "%M%"
rem clear this suite's dumps and failure copies from an earlier run (a stale *-fail-*.txt would look like a current failure)
del /q "%M%\pprep-fail-*.txt" "%M%\cmask-fail-*.txt" "%M%\offskip-fail-*.txt" "%M%\ptile-fail-*.txt" "%M%\skipe-fail-*.txt" "%M%\os-*.bin*" "%M%\pt-*.bin" 2>nul
copy /y out\reticulayer.dll "%M%\" >nul || exit /b 1
copy /y test\VkLayer_reticulayer_test.json "%M%\" >nul || exit /b 1
set FAIL=0
set SPV=test\shader_16.spv test\shader_15.spv
set GAME=test\shader_29.spv test\shader_21.spv test\shader_30.spv test\shader_26.spv test\shader_22.spv test\shader_27.spv test\shader_28.spv test\shader_32.spv test\shader_31.spv test\shader_23.spv
set OVT=out\ovtest.exe "%M%" %SPV%
rem the shader lists: L7 the patched sprite shaders, L8 with #23 (speech bubbles); SM7 / SM8 their smooth= lines
set L7=15 21 22 26 27 28 31
set L8=15 21 22 23 26 27 28 31
set SM7=smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0
set SM8=smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0

echo === %SM7% (patched shaders)
call :run smooth "%SM7%"
call :has "frag #21 sets=1 (smooth twin created)" "no #21 twin pipeline"
for %%S in (21 22 26 27 28 31) do call :has "smooth: patched #%%S" "#%%S was not patched"
for %%S in (21 22 26 27 28 31) do call :hasr "frag #%%S sets=[0-9] (smooth twin created)" "no #%%S twin pipeline"
call :clean

echo === smooth + outline=%L7% (smoother outlines)
call :run outline "%SM7%" "outline=%L7%"
for %%S in (%L7%) do call :hasr "smooth: patched #%%S, .* module created, outline$" "#%%S has no outline"
call :applied

echo === smooth + outline + soften=15 22 (soft edges)
call :run soften "%SM7%" "outline=21 26 27 28 31" "soften=15 22"
rem #22 writes gl_FragDepth and gets the depth bias; #15 has no depth write to bias
call :hasr "smooth: patched #22, .* module created, outline, soft edges, depth bias$" "#22 has no soft edges with depth bias"
call :hasr "smooth: patched #15, .* module created, outline, soft edges, depth bias NOT applied" "#15 has no soft edges"
for %%S in (21 26 27 28 31) do call :hasr "smooth: patched #%%S, .* module created, outline$" "#%%S has no outline"
call :hasnot "outline NOT applied" "outline not applied"

echo === smooth + outline + endbias=22 near (the near end column of each quad stores its depth farther)
call :run endnear "%SM7%" "outline=%L7%" "endbias=22" "end_bias=4 0.002"
call :hasr "smooth: patched #22, .* module created, outline, end bias$" "#22 has no end bias"

echo === smooth + outline + fsr (FSR 1 EASU + sharpen; #23 too)
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%"
for %%S in (21 22 23 26 27 28 31) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1$" "#%%S is not FSR 1"
call :hasr "frag #23 sets=[0-9] (smooth twin created)" "no #23 twin pipeline"

echo === smooth + outline + soften + fsr (soft edges and FSR 1 together)
call :run soften "%SM7%" "outline=21 26 27 28 31" "soften=15 22" "fsr=%L7%"
call :hasr "smooth: patched #22, .* module created, outline, soft edges, depth bias, FSR 1$" "#22 is not soft + FSR 1"

echo === smooth + outline + soften + fsr + wall_gauss=0.7 (built in: the soft-edge cut over the 12 taps with Gauss weights, bilinear at isolated texels)
call :run soften "%SM7%" "outline=21 26 27 28 31" "soften=15 22" "fsr=%L7%" "wall_gauss=0.7"
call :hasr "smooth: patched #22, .* module created, outline, soft edges, depth bias, FSR 1, wall gauss$" "#22 has no wall gauss"
for %%S in (21 26 27 28 31) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1$" "#%%S is not plain outline + FSR 1"
call :has "(wall gauss 0.7)" "wall gauss missing from the config line"

echo === smooth + outline + fsr + fsr_coherence
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "fsr_coherence=%L8%"
for %%S in (%L8%) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1, coherence$" "#%%S lacks coherence"
call :applied
call :clean

echo === smooth + outline + fsr + fsr_alpha (EASU alpha for the #23 bubble icons)
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "fsr_alpha=15 23"
for %%S in (15 23) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1, EASU alpha$" "#%%S lacks EASU alpha"
for %%S in (21 22 26 27 28 31) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1$" "#%%S changed by fsr_alpha"
call :applied
call :clean

echo === smooth + outline + corner_alpha (alpha from the kept corners, bilinear path)
call :run outline "%SM7%" "outline=%L7%" "corner_alpha=15 26 27 28"
for %%S in (15 26 27 28) do call :hasr "smooth: patched #%%S, .* module created, outline, corner alpha$" "#%%S lacks corner alpha"
for %%S in (21 22 31) do call :hasr "smooth: patched #%%S, .* module created, outline$" "#%%S changed by corner_alpha"
call :applied
call :clean

echo === smooth + outline + fsr + fsr_alpha=23 + corner_alpha (the object setup; #23 keeps EASU alpha)
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "fsr_alpha=23" "corner_alpha=15 23 26 27 28"
for %%S in (15 26 27 28) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1, corner alpha$" "#%%S lacks corner alpha with FSR 1"
call :hasr "smooth: patched #23, .* module created, outline, FSR 1, EASU alpha$" "#23 lost EASU alpha"
call :applied
call :clean

echo === smooth + outline + fsr + sprite_sharp=0.25 (built in: the sharpen after EASU on the sprite shaders)
call :run fsr "%SM7%" "outline=%L7%" "fsr=%L7%" "sprite_sharp=0.25"
for %%S in (%L7%) do call :hasr "smooth: patched #%%S, .* module created, outline, FSR 1, sharpen$" "#%%S lacks the sprite sharpen"
call :has "(sprite sharpen 0.25)" "sprite sharpen not in the config line"
call :applied
call :clean

echo === edge_aa (smoothing along straight edges on the world copy; any size)
call :run edgeaa "edge_aa=1" "world_any_size=1"
call :has "world: #15 patched, module created (edge AA 1;" "#15 has no edge AA module"
call :has "; edge AA 1 along straight edges (coherence 0.6-0.8, energy 0.0003-0.001) on the world copy (not the UI)" "edge AA not in the config line"
call :clean

echo === edge_skip_1x (no text measured at 1x here: the scale is unknown, so edge_aa must still run and pass)
call :run edgeaa "edge_aa=1" "world_any_size=1" "edge_skip_1x=1"
call :has "edge_skip_1x: the world edge filters are skipped where the game draws at 1x" "edge_skip_1x not read"
call :hasnot "world copies keep the game's pipeline" "edge_skip_1x skipped without a measured 1x scale"
call :clean

echo === edge_aa_energy (edge_aa's coherence and direction from the energy-weighted tensor; the model must differ from the plain one)
call :run edgeaa "edge_aa=1" "edge_aa_energy=1" "world_any_size=1"
call :has "world: #15 patched, module created (edge AA 1, energy-weighted;" "#15 has no energy-weighted edge AA module"
call :has "; edge AA 1 along straight edges (coherence 0.6-0.8 energy-weighted, energy 0.0003-0.001)" "energy weighting not in the config line"
call :applied
call :clean
rem with edge_depth: the depth twin carries the same edge AA part
call :run edgedepth "edge_aa=1" "edge_aa_energy=1" "edge_depth=1" "world_any_size=1"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1," "no depth twin with energy weighting"
call :clean

echo === edge_depth (edge_aa plus the depth-edge blur: a world pass with a depth attachment, then the copy)
call :run edgedepth "edge_aa=1" "edge_depth=1" "world_any_size=1"
call :has ", plus depth edges 1 (step 0.002, coherence 0.4-0.7, along 5 px)" "depth edges not in the config line"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1," "no depth twin"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1, flat areas skipped," "depth twin without the early exit for flat areas"
findstr /c:"edge depth: copy of the world depth I" "%LOG%" | findstr /c:" made" >nul || (echo FAIL: no depth copy made& set FAIL=1)
call :clean
call :ini "edge_depth=1" "world_any_size=1"
%OVT% nearest %GAME% >nul
call :hasnot "edge depth" "edge_depth without edge_aa must stay off"

echo === edge_crease (edge_depth plus the crease pass: the depth uploaded with a vertical crease, angle 0)
call :run edgecrease "edge_aa=1" "edge_depth=1" "edge_crease=1 0" "world_any_size=1"
call :has ", along 5 px), and creases 1 (angle 0)" "creases not in the config line"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1, with creases," "no depth twin with creases"
call :clean
call :ini "edge_aa=1" "edge_crease=1" "world_any_size=1"
%OVT% edgeaa %GAME% >nul
call :hasnot "creases" "edge_crease without edge_depth must stay off"

echo === seam_blend (sprites mark their pieces' ends in the alpha, by dual-source blending; the world copy blends where an R run meets an L run)
call :run edgeseam "edge_aa=1" "edge_depth=1" "edge_crease=1 0" "world_any_size=1" "seam_blend=22 26 27 28"
call :has ", and creases 1 (angle 0), and seams blended where two marked piece ends meet" "seam blend not in the config line"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1, with creases, seam blend," "no depth twin with the seam blend"
call :clean
rem the sprites: marks with outline (opaque piece-end pixels store alpha 254 / 253; pass 15 checks them, the other passes read them as 255)
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "edge_aa=1" "edge_depth=1" "seam_blend=21 22 26 27 28"
for %%S in (22 26 27 28) do call :hasr "smooth: patched #%%S, .* module created, outline.*, seam marks" "#%%S has no seam marks"
call :hasr "vert #29 frag #22 .*(smooth twin created, dual-source blend)" "#22 has no dual-source twin pipeline"
call :applied
call :clean
call :ini "outline=26" "edge_aa=1" "world_any_size=1" "seam_blend=26"
%OVT% edgeaa %GAME% >nul
call :has "seam blend NOT applied (needs edge_depth)" "seam_blend without edge_depth must say so"
call :hasnot ", seam marks" "seam marks without edge_depth must stay off"

echo === hole_fill (magnified opaque sprite pixels mark their alpha 252; the world copy fills 1-2 pixel holes the marks and depth enclose)
call :run edgehole "edge_aa=1" "edge_depth=1" "edge_crease=1 0" "world_any_size=1" "seam_blend=22 26 27 28" "hole_fill=22 26 27 28"
call :has ", and seams blended where two marked piece ends meet, and enclosed 1-2 pixel holes filled" "hole fill not in the config line"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1, with creases, seam blend, hole fill," "no depth twin with the hole fill"
call :clean

echo === crease_flags (the depth flags from a compute pass after each depth copy; the world copy reads them: the same pixels)
%OVT% depthflags || set FAIL=1
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :cflags %%T

echo === edge_aa_prepass (edge_aa's Sobel products from a compute pass on the world image; the world copy reads them: the same pixels)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :pprep %%T 1 flags
call :pprep edgedepth 1 energy
call :pprep edgedepth 1 noflags

echo === crease_mask (the blur branches, weights and directions from a compute pass after the flag pass; the same pixels)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :cmask %%T 1 pp
call :cmask edgehole 1 nopp
call :cmask edgedepth 1 nopp

echo === edge_off_skip (the depth copy and its passes left out while the override is off; the same pixels off and on)
for %%T in (edgedepth edgehole) do call :offskip %%T

echo === pass_tiles (the flag and mask passes read through group-shared tiles; the same flags and pixels, byte for byte)
set OVTEST_TILES=1
%OVT% depthflags > "%M%\ptile-flags.txt" || (findstr /c:"FAIL" "%M%\ptile-flags.txt"& echo FAIL: depthflags with group tiles& set FAIL=1)
set OVTEST_TILES=
findstr /c:"flag module with group tiles" "%M%\ptile-flags.txt" >nul || (echo FAIL: depthflags did not build the tiled module& set FAIL=1)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :ptile %%T 1 plain
call :ptile edgedepth 1 energy
call :ptile edgehole 1 defer
rem built in: the defaults alone give the tiled passes
call :fresh
> "%INI%" (echo [test]& echo defaults=1& echo world_any_size=1)
rem (the run's own model knows the keys of its mode only, not the whole built-in setup: its result is not counted here)
%OVT% edgehole %GAME% > "%M%\ptile-out.txt"
call :has "crease flags: flag pass made (group tiles)" "the defaults: no tiled flag pass"
call :has "crease mask: mask pass made (group tiles)" "the defaults: no tiled mask pass"
echo pass_tiles built in: checked
call :has ", the depth copy and its passes left out while the override is off" "the defaults: edge_off_skip not on"
echo edge_off_skip built in: checked

echo === edge_defer_copy (the depth copy recorded late: dropped when the world pass begins again in the same command buffer; the same pixels)
for %%A in ("edgecrease 0 1" "edgehole 0 1" "edgecrease 1 1" "edgehole 1 1" "edgecrease 2 1" "edgecrease 1 0" "edgecrease 3 1" "edgehole 3 1" "edgecrease 3 0" "edgecrease 4 1" "edgecrease 5 1" "edgecrease 6 1" "edgecrease 7 1") do call :skipe %%~A
rem the sprites: hole marks with outline (pass 15 checks them, the other passes read them as 255)
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "edge_aa=1" "edge_depth=1" "seam_blend=21 22 26 27 28" "hole_fill=22 26 27 28"
for %%S in (22 26 27 28) do call :hasr "smooth: patched #%%S, .* module created, outline.*, seam marks, hole marks" "#%%S has no hole marks"
call :hasr "vert #29 frag #22 .*(smooth twin created, dual-source blend)" "#22 has no dual-source twin pipeline"
call :applied
call :clean
rem hole marks alone (no seam_blend list): the dual-source twin still comes, the marks still go in
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "edge_aa=1" "edge_depth=1" "hole_fill=22 26 27 28"
for %%S in (22 26 27 28) do call :hasr "smooth: patched #%%S, .* module created, outline.*, hole marks" "#%%S has no hole marks without seam_blend"
call :hasnot ", seam marks" "seam marks without seam_blend"
call :hasr "vert #29 frag #22 .*(smooth twin created, dual-source blend)" "#22 has no dual-source twin pipeline with hole marks alone"
call :clean
call :ini "outline=26" "edge_aa=1" "world_any_size=1" "hole_fill=26"
%OVT% edgeaa %GAME% >nul
call :has "hole fill NOT applied (needs edge_depth)" "hole_fill without edge_depth must say so"
call :hasnot ", hole marks" "hole marks without edge_depth must stay off"

echo === upscale=15 (FSR 1 EASU on magnified 2D draws, colour key left out of the colour)
call :run upscale "upscale=15"
call :has "upscale: #15 from 1.25x: premultiplied created" "no premultiplied upscale twin"
call :has ", straight created" "no straight upscale twin"
call :has "(smooth twin created, straight alpha)" "no straight-alpha pipeline twin"
call :clean

echo === upscale=15 + upscale_branch=1 (the filter skipped where not magnified: the same checks, 1:1 and minified rows exact)
call :run upscale "upscale=15" "upscale_branch=1"
call :has "upscale: #15 from 1.25x: premultiplied created, branch" "no premultiplied upscale twin with the branch"
call :has ", straight created, branch" "no straight upscale twin with the branch"
call :has "#15 (from 1.25x, branch)" "upscale_branch not in the config line"
call :applied
call :clean

echo === upscale=15 + upscale_sharp=1 + upscale_text_atlas=8 1 (the 8x5 test texture counts as a font atlas: without a twin it takes the plain upscale twin)
call :ini "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 1"
%OVT% upscale %GAME% > "%M%\atlas-out.txt" || set FAIL=1
type "%M%\atlas-out.txt" | findstr /c:"FAIL" /c:"glyph:"
findstr /c:"glyph: font atlas without a twin, plain upscale twin" "%M%\atlas-out.txt" >nul || (echo FAIL: the font-atlas glyph was not checked& set FAIL=1)
call :has "#15 (from 1.25x, sharpen 1)" "upscale config line changed"
call :sumr "text draws [1-9]" "the font atlas was not counted as text"
call :clean

echo === upscale=15 + upscale_sharp=1 + upscale_soft=0.4 (edges moved towards bilinear)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_soft=0.4"
call :has "#15 (from 1.25x, sharpen 1, soft 0.4)" "soft not in the config line"
call :has "premultiplied created, soft (" "no premultiplied soft twin"
call :has "straight created, soft (" "no straight soft twin"
call :applied
call :clean

echo === text_redraw=copy (debug: font atlases read through nearest twins at the scale measured per draw, with the game's pipeline: rows exactly nearest)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 1" "text_redraw=copy"
call :has "text redraw: copy (debug) at the UI scale (1.25-8x, measured per draw)" "text_redraw config text"
for %%S in ("2x made, 16x10" "2.5x made, 20x13" "3x made, 24x15" "8x made, 64x40") do findstr /c:"text redraw: twin of I" "%LOG%" | findstr /c:" 8x5 at %%~S (copy)" >nul || (echo FAIL: no twin of the 8x5 atlas at %%~S& set FAIL=1)
findstr /r /c:" 8x5 at [4-7]x made" "%LOG%" && (echo FAIL: a twin at a scale never drawn& set FAIL=1)
call :sumr "draws through a twin [1-9][0-9]* (2x [1-9][0-9]*, 2.5x [1-9][0-9]*, 3x [1-9][0-9]*, 8x [1-9]" "draws through twins not at 2x, 2.5x, 3x and 8x only"
findstr /c:"text draws by measured scale: " "%SUM%" | findstr /c:" 1.00x " | findstr /c:" 2.50x " >nul || (echo FAIL: 1x and 2.5x text draws not measured& set FAIL=1)
findstr /c:"text drawn at 2.50x" "%LOG%" | findstr /c:"twins at that scale" >nul || (echo FAIL: no 2.5x twin note& set FAIL=1)
findstr /c:"text drawn at 1.00x" "%LOG%" | findstr /c:"not magnified" >nul || (echo FAIL: no 1x note& set FAIL=1)
call :hasnot "twin FAILED" "a twin was not made"
call :clean

echo === text_redraw=copy + upscale_text_atlas=8 2 + text_redraw_atlas=1 (a big font: outside the font-atlas rule, a redraw candidate; once its twin exists its draws are text)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 2" "text_redraw=copy" "text_redraw_atlas=1"
call :has "text redraw: copy (debug) at the UI scale (1.25-8x, measured per draw), atlases from 1:1 tried" "text_redraw_atlas config text"
for %%S in ("2x made, 16x10" "2.5x made, 20x13" "3x made, 24x15" "8x made, 64x40") do findstr /c:"text redraw: twin of I" "%LOG%" | findstr /c:" 8x5 at %%~S (copy)" >nul || (echo FAIL: no twin of the big-font atlas at %%~S& set FAIL=1)
call :sumr "draws through a twin [1-9][0-9]* (2x [1-9][0-9]*, 2.5x [1-9][0-9]*, 3x [1-9][0-9]*, 8x [1-9]" "big-font draws not through twins at 2x, 2.5x, 3x and 8x"
call :sumr "big-font text draws (atlases outside the font-atlas rule) [1-9]" "no big-font text draws"
call :clean

echo === text_redraw=copy + upscale_text_atlas=8 2 (the 8x5 atlas is 1.6:1, under the 4:1 candidate rule: no twin, no text draws)
call :ini "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 2" "text_redraw=copy"
rem ovtest expects redrawn rows whenever text_redraw is on: here there must be none, so only the log counts
%OVT% upscale %GAME% >nul
call :hasnot "text redraw: twin of" "a twin of an atlas outside both rules"
call :sum "big-font text draws (atlases outside the font-atlas rule) 0" "big-font text draws without a candidate"
call :clean

echo === text_redraw=1 without the game's fonts (the atlas is not redrawn: no twin, the plain upscale twin)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 1" "text_redraw=1" "text_redraw_gate=0.2"
call :has "text redraw: from the font outline at the UI scale (1.25-8x, measured per draw) (gate 0.2)" "text_redraw=1 config text"
call :hasr "WARNING text redraw: .* not redrawn (UIGraphics.far not found, " "no fallback message"
call :hasnot "text redraw: twin of" "a twin without fonts"
call :clean
call :hasnot "Simoleon" "the Simoleon with defaults=0 and no text_redraw_simoleon"

echo === text_redraw=1 + text_redraw_simoleon=1 (the config line; the glyph itself: trtest below)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_text_atlas=8 1" "text_redraw=1" "text_redraw_simoleon=1"
call :has "measured per draw) (gate 0.15), Simoleon from its own outline" "text_redraw_simoleon=1 not in the config line"
call :clean

echo === upscale=15 + upscale_soft=0.4 + upscale_text_atlas=8 1 (a font atlas without a twin: the plain upscale twin with soft)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_soft=0.4" "upscale_text_atlas=8 1"
call :has "#15 (from 1.25x, sharpen 1, soft 0.4)" "soft not in the config line"
call :applied
call :clean

echo === upscale=15 + upscale_portraits=0 0.2 8x5 + upscale_text_atlas=8 1 (the 8x5 texture takes the portrait twin: no sharpen, soft 0.2, before the text rule)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_soft=0.4" "upscale_text_atlas=8 1" "upscale_portraits=0 0.2 8x5"
call :has ", portraits sharpen 0 soft 0.2 on 8x5)" "portraits not in the config line"
findstr /c:"premultiplied created, soft (" "%LOG%" | findstr /c:"upscale portraits:" >nul || (echo FAIL: no premultiplied portrait twin with soft& set FAIL=1)
call :hasr "upscale portraits: P[0-9]* twin created" "no portrait pipeline twin"
call :applied
call :clean

echo === upscale=15 + upscale_portraits=0 0.2 9x5 (a size 1 px off: the 8x5 texture keeps the plain twin, sharpen 1)
call :run upscale "upscale=15" "upscale_sharp=1" "upscale_portraits=0 0.2 9x5"
call :has ", portraits sharpen 0 soft 0.2 on 9x5)" "portraits not in the config line"
call :clean

echo === panel_scale=4 + panel_scale_skip=64x3 (a 16x10 panel target drawn into its twin at 4x and read from it 1:1)
call :run panel "panel_scale=4" "panel_scale_skip=64x3"
call :has "panel scale: small UI targets rendered at 4x (forced) (not 64x3)" "panel_scale config text"
findstr /c:"framebuffer (I" "%LOG%" | findstr /c:"gets a twin at 4x, 64x40" >nul || (echo FAIL: no 4x twin of the 16x10 panel& set FAIL=1)
findstr /c:"64x3 framebuffer" "%LOG%" | findstr /c:"panel scale:" && (echo FAIL: the skipped target was considered& set FAIL=1)
call :has "a twin at 4x is read at 4.00x (4.000 x 0.000) into 64x3" "the twin read not measured 1:1"
call :sumr "passes into twins 2, reads of twins 6 (0 not at the twin's scale, 0 left on the game image)" "panel summary counts"
call :sum "twins read by other shaders than #15 0, draws with a fixed viewport in twin passes 0, twins that failed 0," "panel summary, foreign or failed"
call :sum "framebuffers left at 1x 0, twins dropped 0, transfers on panels with a twin 0" "panel summary, refused, dropped or transfers"
call :clean

echo === panel_scale=2.5 + panel_scale_skip=64x3 (a fractional twin, 40x25: the quad's edge at 13.75 twin pixels, 14 drawn, read back as 22 coloured target pixels; 13 would give 21)
call :run panel "panel_scale=2.5" "panel_scale_skip=64x3"
call :has "panel scale: small UI targets rendered at 2.5x (forced) (not 64x3)" "fractional panel_scale config text"
findstr /c:"framebuffer (I" "%LOG%" | findstr /c:"gets a twin at 2.5x, 40x25" >nul || (echo FAIL: no 2.5x twin of the 16x10 panel& set FAIL=1)
call :clean

echo === panel_scale=4 + a panel with a depth (as the game's event inset: the depth cleared with vkCmdClearDepthStencilImage, loaded in the pass, a depth-tested draw)
set OVTEST_PANEL_DEPTH=1
call :run panel "panel_scale=4" "panel_scale_skip=64x3"
set OVTEST_PANEL_DEPTH=
call :has "panel scale: a depth clear repeated on a twin (a panel drawn with depth)" "the depth clear not repeated on the twin"
call :sum "transfers on panels with a twin 0, clears repeated on twins (colour 2, depth 4);" "panel depth, clear counts"
findstr /c:"shared depth twins made 1 (" "%SUM%" | findstr /c:"given to 2 panels;" | findstr /c:"uncleared 0; depths read by a shader 0)" >nul || (echo FAIL: the two panels' depths not one shared twin& set FAIL=1)
call :clean

echo === panel_scale=4 + 100 panels made, drawn and destroyed with no present (as the first-launch expansion import): each twin freed with its panel, never more than 2 alive
set OVTEST_PANEL_CHURN=1
call :run panel "panel_scale=4" "panel_scale_skip=64x3"
set OVTEST_PANEL_CHURN=
call :sum "twins freed with their destroyed panels 101;" "destroyed panels' twins not freed with them"
call :sum "panel twins 0 MB in 0 (peak 0 MB, 2)" "destroyed panels' twins piled up"
call :clean

echo === panel_scale=4 + the panel copied to a buffer (as the game saving a lot or Sim picture): the twin scaled into it first, 5 coloured pixels per row
set OVTEST_PANEL_READBACK=1
call :run panel "panel_scale=4" "panel_scale_skip=64x3"
set OVTEST_PANEL_READBACK=
call :sum "transfers on panels with a twin 0," "panel readback counted as a transfer the twin misses"
call :sum "read-backs of panels with the twin scaled into them first 1" "panel readback not scaled from the twin"
call :clean

echo === panel_scale=4 + a panel drawn once, then every twin remade (as the neighbourhood's house pictures): still shown and read back
set OVTEST_PANEL_READBACK=1
for %%O in (1 2) do for %%Q in (4 2.5) do call :ponce %%O %%Q
set OVTEST_PANEL_READBACK=

echo === panel_scale off (the same test without it: the panel at 1x, 20 coloured pixels, so the run must fail)
call :ini
%OVT% panel %GAME% >nul && (echo FAIL: the panel test passes without panel_scale: it does not see the twin& set FAIL=1)

echo === panel_scale=4 + enabled=0 (the override off turns panel_scale off too: no twin, so the run must fail)
call :fresh
> "%INI%" (echo [test]& echo defaults=0& echo enabled=0& echo panel_scale=4)
%OVT% panel %GAME% >nul && (echo FAIL: panel_scale with enabled=0& set FAIL=1)
call :hasnot "gets a twin at" "a panel twin with enabled=0"

echo === sprite_cache (built in: #26 copies per texture; the built-in setup: frames B and C read the copies, they must match frame A on the twin)
call :fresh
> "%INI%" (echo [test]& echo enabled=1& echo sprite_cache=1)
%OVT% spcache %GAME% || set FAIL=1
call :has "sprite cache: #21 #22 #26 copies per texture (16-bit colour)" "sprite_cache not in the log"
call :clean

echo === picture_cache (built in: #15 pictures enlarged once; frames B and C read the copies, they must match frame A on the twin)
call :fresh
> "%INI%" (echo [test]& echo enabled=1& echo picture_cache=1)
%OVT% piccache %GAME% || set FAIL=1
call :has "picture cache: #15 pictures enlarged once" "picture_cache not in the log"
call :clean

echo === edgebig (built in: the world edge filters at 1280x720, timed)
call :fresh
> "%INI%" (echo [test]& echo enabled=1)
set OVTEST_SIZE=1280x720
%OVT% edgebig %GAME% || set FAIL=1
set OVTEST_SIZE=
call :has "products read, mask read" "the world twin does not read the passes' images"
call :clean

echo === spritebig (floors and walls at 1280x720 on the twin, timed)
set OVTEST_SIZE=1280x720
call :fresh
> "%INI%" (echo [test]& echo enabled=1& echo sprite_cache=0)
%OVT% spritebig %GAME% || set FAIL=1
call :clean

echo === spritebig (sprite_cache: floors and walls read from copies at 2x and 3x, against their first frame)
set OVTEST_COPIES=5
for %%k in (2 3) do (
  call :fresh
  > "%INI%" (echo [test]& echo enabled=1& echo sprite_cache=1)
  set OVTEST_K=%%k
  %OVT% spritebig %GAME% || set FAIL=1
  call :clean
)
set OVTEST_COPIES=
set OVTEST_K=
set OVTEST_SIZE=

echo === override off (enabled=0)
> "%INI%" (echo [test]& echo defaults=0& echo enabled=0& echo smooth=15:0.0)
%OVT% nearest %GAME% || set FAIL=1

echo === defaults=0 and nothing else (no filter)
> "%INI%" (echo [test]& echo defaults=0)
%OVT% nearest %GAME% || set FAIL=1

echo === no ini: the built-in defaults (upscale=15 included)
call :fresh
del "%INI%"
%OVT% upscale %GAME% || set FAIL=1
call :defaults

echo === the shipped reticulayer.ini (every setting commented out), read as the game reads it: the built-in defaults
call :fresh
copy /y reticulayer.ini "%M%\" >nul || set FAIL=1
set RETICULAYER_GAME_INI=1
%OVT% upscale %GAME% || set FAIL=1
set RETICULAYER_GAME_INI=
call :defaults

echo === the game's [filter]: every feature as built in (feature keys, values and defaults=0 are not read), and [test] is not read
call :fresh
> "%INI%" (echo [filter]& echo defaults=0& echo smooth=15:0.0& echo outline=0& echo edge_aa=1 0.1 0.2 0.0001 0.002& echo upscale_soft=2& echo edge_crease=0& echo world_any_size=1& echo [test]& echo enabled=0)
set RETICULAYER_GAME_INI=1
%OVT% nearest >nul
set RETICULAYER_GAME_INI=
call :has "filter override: ON, targets: smooth #21 set 0 binding 0" "game ini: not the built-in smooth list, or [test] read"
call :hasnot "smooth #15" "game ini: smooth= list read"
call :has "; outline #21 #22 #23 #26 #27 #28 #31" "game ini: outline=0 read"
call :has "edge AA 1 along straight edges (coherence 0.6-0.8" "game ini: edge_aa values read"
call :has "soft 0.3" "game ini: upscale_soft value read"
call :has "and creases" "game ini: edge_crease=0 read"
call :has "UI redraw: known UI pictures" "game ini: ui_redraw not on by default"
call :hasnot "defaults=0" "game ini: defaults=0 read"
call :hasnot "TEST: any size" "game ini: world_any_size read"
rem enabled=0: the override starts off
call :fresh
> "%INI%" (echo [filter]& echo enabled=0)
set RETICULAYER_GAME_INI=1
%OVT% nearest >nul
set RETICULAYER_GAME_INI=
call :has "filter override: OFF, targets: smooth #21" "game ini: enabled=0 not read"
rem ui_redraw=0: a player setting, read in the game too
call :fresh
> "%INI%" (echo [filter]& echo ui_redraw=0)
set RETICULAYER_GAME_INI=1
%OVT% nearest >nul
set RETICULAYER_GAME_INI=
call :has "text redraw: from the font outline" "game ini: text redraw off with ui_redraw=0"
call :hasnot "UI redraw: known" "game ini: ui_redraw=0 not read"
rem the log in the game: short by default (setup and problems), every line with verbose_log=1
call :fresh
> "%INI%" (echo [filter])
set RETICULAYER_GAME_INI=1
%OVT% nearest >nul
set RETICULAYER_GAME_INI=
call :has "short log (verbose_log=1" "game ini: the short log not announced"
call :has "filter override: ON, targets:" "short log: the settings line missing"
call :hasnot "vkCreateShaderModule:" "short log: an object line written"
call :fresh
> "%INI%" (echo [filter]& echo verbose_log=1)
set RETICULAYER_GAME_INI=1
%OVT% nearest >nul
set RETICULAYER_GAME_INI=
call :has ", verbose log" "game ini: verbose_log=1 not read"
call :has "vkCreateShaderModule:" "verbose log: no object lines"

echo === ui_redraw: the boxes of the round menu with round corners (at 3x and 1.5x, upside down on a clear target, all places taken; other draws and 1x untouched)
call :ini "text_redraw=1" "ui_redraw=1"
%OVT% roundbox test\shader_05.spv test\shader_04.spv || set FAIL=1
call :sum "round menu boxes drawn 272, left as they are 349" "round menu: other draws taken for a box, or boxes missed"
call :clean
rem ui_redraw=0: the game's own boxes
call :ini "text_redraw=1" "ui_redraw=0"
%OVT% roundbox test\shader_05.spv test\shader_04.spv >nul && (echo FAIL: the round menu test passes with ui_redraw=0: it does not see the corners& set FAIL=1)
call :sum "round menu boxes drawn 0, left as they are 0" "the round menu test with ui_redraw=0 did not run to its end"
call :has "vkCreateGraphicsPipelines: P" "no log of the round menu test with ui_redraw=0"
call :hasnot "round menu:" "round menu twins with ui_redraw=0"

echo === text redraw self-test (needs the game's UIGraphics\UIGraphics.far one folder up; skipped without it)
if exist "..\UIGraphics\UIGraphics.far" (out\trtest.exe "..\UIGraphics\UIGraphics.far" selftest || set FAIL=1) else echo skipped: no UIGraphics.far
echo === ui_redraw: every picture of uipictures.txt found and redrawn, then three and a speech bubble drawn through the layer (needs UIGraphics.far and Sprites.iff too)
if not exist "..\UIGraphics\UIGraphics.far" (echo skipped: no UIGraphics.far& goto nopics)
out\trtest.exe "..\UIGraphics\UIGraphics.far" pictures "%M%\picture.bin" || set FAIL=1
echo === ui_redraw: every catalog icon of caticons.h found and drawn; one of them through the layer too (needs the game's files)
out\trtest.exe "..\UIGraphics\UIGraphics.far" catalog "%M%\picture.bin5" || set FAIL=1
if not exist "%M%\UIGraphics" mkdir "%M%\UIGraphics"
rem a hard link where the folders share a drive (the archive is 55 MB)
mklink /h "%M%\UIGraphics\UIGraphics.far" "..\UIGraphics\UIGraphics.far" >nul 2>nul || copy /y "..\UIGraphics\UIGraphics.far" "%M%\UIGraphics\" >nul
if not exist "%M%\GameData" mkdir "%M%\GameData"
copy /y "..\GameData\Sprites.iff" "%M%\GameData\" >nul
copy /y "..\GameData\floors.iff" "%M%\GameData\" >nul
set OBJ=GameData\Objects ExpansionShared ExpansionPack4 ExpansionPack6
for %%d in (%OBJ%) do (
    if not exist "%M%\%%d" mkdir "%M%\%%d"
    mklink /h "%M%\%%d\%%~nd.far" "..\%%d\%%~nd.far" >nul 2>nul || copy /y "..\%%d\%%~nd.far" "%M%\%%d\" >nul
)
call :run upscale "upscale=15" "upscale_sharp=1" "text_redraw=1" "ui_redraw=1"
call :has "UI redraw: known UI pictures drawn from shapes" "ui_redraw config text"
call :has "44x15 at 3x made, 132x45 (picture cpanel\Buttons\Speed1.bmp" "no picture twin"
call :has "800x52 at 3x made, 2400x156 (picture NghUI\banner_neighborhood.bmp" "no twin of a picture as wide as a font atlas"
call :has "800x600 at 3x made, 2400x1800 (picture Nbhd\CreateACharBack.BMP" "no twin of a picture redrawn in parts"
rem each: four frames of two draws: the first frame before the twin is made, then never the filter (the last one stretched; the one in parts: three frames; the catalog icon: two before, as a thread draws it)
call :sum "picture draws through a twin 20, through the filter instead 10; catalog icons drawn 1, left as they are 0" "picture draws filtered once the twin is there"
call :has "74x37 at 3x made, 222x111 (catalog icon GameData\floors.iff 8" "no twin of a catalog icon"
call :hasnot "known pictures are not in the game" "a known picture not found"
call :clean
call :run fsr "%SM8%" "outline=%L8%" "fsr=%L8%" "text_redraw=1" "ui_redraw=1"
call :has "64x64 at 3x made, 192x192 (picture Sprites.iff\102-0" "no speech bubble twin"
call :sum "picture draws through a twin 6, through the filter instead 3" "speech bubble filtered once the twin is there"
call :clean
del /q "%M%\picture.bin" "%M%\picture.bin2" "%M%\picture.bin3" "%M%\picture.bin4" "%M%\picture.bin5" "%M%\GameData\floors.iff" "%M%\UIGraphics\UIGraphics.far" "%M%\GameData\Sprites.iff"
for %%d in (%OBJ%) do (
    del /q "%M%\%%d\%%~nd.far"
    rmdir "%M%\%%d"
)
rmdir "%M%\UIGraphics" "%M%\GameData"
:nopics
echo === the text redraw with the installed Comic Sans MS (skipped where it is not installed)
if exist "..\UIGraphics\UIGraphics.far" (out\trtest.exe "..\UIGraphics\UIGraphics.far" selftest-installed || set FAIL=1) else echo skipped: no UIGraphics.far
echo === proxy code patches: the fast_sprites check against the game's sprite conversion; the search for the patched code; res_1080_15x on a made-up mode list; native_res; the output folder; the original import table; the mouse cursors; smooth_sims on a made-up animator
out\ratest.exe || set FAIL=1

if %FAIL%==1 (echo TESTS FAILED& exit /b 1)
echo ALL TESTS PASSED
exit /b 0

rem ---- the helpers ----

rem the log and summary of the last run gone
:fresh
if exist "%LOG%" del "%LOG%"
if exist "%SUM%" del "%SUM%"
exit /b 0

rem the ini: [test], defaults=0, enabled=1, then each argument as a line ("key=value"); :run skips its first (the mode)
:ini
call :fresh
> "%INI%" (echo [test]& echo defaults=0& echo enabled=1)
for %%K in (%*) do if defined SKIP (set SKIP=) else >> "%INI%" echo %%~K
exit /b 0

rem %1 the mode, then the ini's keys: write the ini and run ovtest
:run
set SKIP=1
call :ini %*
%OVT% %1 %GAME% || set FAIL=1
exit /b 0

rem <1: the panel's framebuffer destroyed, 2: kept> <the remake's scale>: a panel drawn once at 4x survives the remake
:ponce
echo --- framebuffer %1, remade at %2x
set OVTEST_PANEL_ONCE=%1
call :run panel "panel_scale=4" "panel_scale_skip=64x3" "panel_remake=%2"
set OVTEST_PANEL_ONCE=
call :has "panel scale: UI scale %2x measured (twins were at 4x)" "no remake: the test checks nothing"
call :sum "0 left on the game image)" "the panel read from the game image after a remake"
call :sum "read-backs of panels with the twin scaled into them first 1" "panel readback after a remake not scaled from the twin"
call :clean
exit /b 0

rem "text" "what failed": the log (:has, :hasr regex) or the summary (:sum, :sumr) must have the text
:has
findstr /c:%1 "%LOG%" >nul && exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0
:hasr
findstr /r /c:%1 "%LOG%" >nul && exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0
:sum
findstr /c:%1 "%SUM%" >nul && exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0
:sumr
findstr /r /c:%1 "%SUM%" >nul && exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0

rem "text" "what failed": the log (:hasnot) or the summary (:sumnot) must not have the text (shown if found)
:hasnot
findstr /c:%1 "%LOG%" || exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0
:sumnot
findstr /c:%1 "%SUM%" || exit /b 0
echo FAIL: %~2
set FAIL=1
exit /b 0

rem no FAILED in the log (%1: what ran, for the message)
:clean
findstr /c:"FAILED" "%LOG%" || exit /b 0
if "%~1"=="" (echo FAIL: see reticulayer.log) else echo FAIL: %~1: see reticulayer.log
set FAIL=1
exit /b 0

rem no NOT applied in the log
:applied
call :hasnot "NOT applied" "an option was not applied"
exit /b 0

rem ovtest's output %1 for a failed run: its FAIL lines shown, kept as %2 (if given); %3 what ran
:outfail
if not "%~2"=="" copy /y %1 %2 >nul
findstr /c:"FAIL" %1
echo FAIL: %~3
set FAIL=1
exit /b 0

rem the world keys of an edge mode %1: CI the creases (none for edgedepth), CS the marks (edgeseam, edgehole)
:world
set CI="edge_crease=1 0"
if %1==edgedepth set CI="edge_crease=0"
set CS=
if %1==edgeseam set CS="seam_blend=22 26 27 28"
if %1==edgehole set CS="seam_blend=22 26 27 28" "hole_fill=22 26 27 28"
exit /b 0

rem crease_flags: %1 mode
:cflags
call :world %1
call :ini "edge_aa=1" "edge_depth=1" %CI% "world_any_size=1" %CS% "crease_flags=1"
%OVT% %1 %GAME% > "%M%\cflags-out.txt" || call :outfail "%M%\cflags-out.txt" "" "%1 with crease_flags=1"
call :has ", depth flags from a compute pass" "%1: crease flags not in the config line"
call :has "crease flags: flag pass made" "%1: no flag pass"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1,.* flags read, fnv" "%1: the depth twin does not read the flags"
call :sumr "; flag passes [1-9][0-9]*, skipped (the game's compute state in the command buffer) 0" "%1: no flag pass recorded"
call :sumr "world copies with depth edges [1-9]" "%1: the depth twin was not drawn"
call :clean %1
echo %1 with crease_flags=1 done
exit /b 0

rem edge_aa_prepass: %1 mode, %2 the key, %3 flags / energy (edge_aa_energy=1) / noflags (crease_flags=0)
:pprep
call :world %1
set CF="crease_flags=1"
if %3==noflags set CF="crease_flags=0"
set CE="edge_aa_energy=0"
if %3==energy set CE="edge_aa_energy=1"
call :ini "edge_aa=1" %CE% "edge_depth=1" %CI% "world_any_size=1" %CS% %CF% "edge_aa_prepass=%2"
%OVT% %1 %GAME% > "%M%\pprep-out.txt" || call :outfail "%M%\pprep-out.txt" "%M%\pprep-fail-%1-%2-%3.txt" "%1 with edge_aa_prepass=%2 %3"
call :has ", edge AA products from a compute pass (16-bit)" "%1 %2 %3: the pre-pass not in the config line"
call :has "edge AA pre-pass: products pass made" "%1 %2 %3: no products pass"
call :has ": products pass ready" "%1 %2 %3: the products pass has no world image"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1,.* products read, fnv" "%1 %2 %3: the depth twin does not read the products"
call :sumr "; products passes [1-9][0-9]*, skipped 0" "%1 %2 %3: no products pass recorded"
call :sumr "world copies with depth edges [1-9]" "%1 %2 %3: the depth twin was not drawn"
call :clean "%1 %2 %3"
echo %1 with edge_aa_prepass=%2 %3 done
exit /b 0

rem crease_mask: %1 mode, %2 the key, %3 pp / nopp (edge_aa_prepass=0)
:cmask
call :world %1
set CP="edge_aa_prepass=1"
if %3==nopp set CP="edge_aa_prepass=0"
call :ini "edge_aa=1" "edge_depth=1" %CI% "world_any_size=1" %CS% "crease_flags=1" %CP% "crease_mask=%2"
%OVT% %1 %GAME% > "%M%\cmask-out.txt" || call :outfail "%M%\cmask-out.txt" "%M%\cmask-fail-%1-%2-%3.txt" "%1 with crease_mask=%2 %3"
call :has ", blur weights from a compute pass (16-bit)" "%1 %2 %3: the mask not in the config line"
call :has "crease mask: mask pass made" "%1 %2 %3: no mask pass"
call :hasr "edge depth: P[0-9]* twin made (depth at set 1,.* mask read, fnv" "%1 %2 %3: the depth twin does not read the mask"
call :sumr "; mask passes [1-9]" "%1 %2 %3: no mask pass recorded"
call :sumr "; flag passes [1-9][0-9]*, skipped (the game's compute state in the command buffer) 0" "%1 %2 %3: a flag pass skipped"
call :sumr "world copies with depth edges [1-9]" "%1 %2 %3: the depth twin was not drawn"
call :clean "%1 %2 %3"
echo %1 with crease_mask=%2 %3 done
exit /b 0

rem edge_off_skip: %1 mode; one run's sequence: ovtest.cpp at OVTEST_OFF. Key off and on: the same pixels with the
rem override off and at the end
:offskip
call :world %1
call :osrun %1 0 plain
call :osrun %1 1 key
fc /b "%M%\os-0.bin" "%M%\os-1.bin" >nul || (echo FAIL: %1: edge_off_skip=1 changes the pixels after the override is on again& set FAIL=1)
fc /b "%M%\os-0.bin.off" "%M%\os-1.bin.off" >nul || (echo FAIL: %1: edge_off_skip=1 changes the pixels with the override off& set FAIL=1)
fc /b "%M%\os-0.bin" "%M%\os-0.bin.off" >nul && (echo FAIL: %1: the override off and on give the same pixels, the A/B proves less& set FAIL=1)
echo %1: edge_off_skip done
exit /b 0

rem one run: %2 the key, %3 OVTEST_OFF
:osrun
if exist "%M%\os-%2.bin" del "%M%\os-%2.bin"
if exist "%M%\os-%2.bin.off" del "%M%\os-%2.bin.off"
call :ini "edge_aa=1" "edge_aa_energy=1" "edge_depth=1" "edge_crease=1 0" "world_any_size=1" %CS% "crease_flags=1" "edge_aa_prepass=1" "crease_mask=1" "edge_defer_copy=1" "pass_tiles=1" "edge_off_skip=%2"
set OVTEST_DUMP=%M%\os-%2.bin
set OVTEST_OFF=%3
%OVT% %1 %GAME% > "%M%\offskip-out.txt" || call :outfail "%M%\offskip-out.txt" "%M%\offskip-fail-%1-%2.txt" "%1 edge_off_skip=%2"
set OVTEST_DUMP=
set OVTEST_OFF=
findstr /c:"override on again, before a world pass" "%M%\offskip-out.txt" >nul || (echo FAIL: %1 %2: the override was not switched& set FAIL=1)
if not exist "%M%\os-%2.bin.off" (echo FAIL: %1 %2: no pixels written with the override off& set FAIL=1)
call :clean "%1 %2"
if %2==0 call :sum "; depth copies 3;" "%1: without the key not 3 depth copies, the A/B proves less"
if %2==0 call :sumnot "edge_off_skip" "%1: edge_off_skip counted without the key"
if %2==1 call :sum "; depth copies 2;" "%1: with the key not 2 depth copies"
if %2==1 call :sum "override was off 1" "%1: the world pass left out not counted"
if %2==1 call :has ", the depth copy and its passes left out while the override is off" "%1: the key not in the config line"
exit /b 0

rem pass_tiles: %1 mode, %2 edge_aa_prepass, %3 plain / energy / defer (edge_defer_copy=1). Key off and on must give the
rem same bytes; edge_aa 0.5 and edge_depth 0.5 must give others (the passes' outputs move pixels here: the A/B is not empty)
:ptile
call :world %1
set CE="edge_aa_energy=0"
if %3==energy set CE="edge_aa_energy=1"
set CD="edge_defer_copy=0"
if %3==defer set CD="edge_defer_copy=1"
call :ptrun %1 %2 %3 0 1 1
call :ptrun %1 %2 %3 1 1 1
call :ptrun %1 %2 %3 0 0.5 1
call :ptrun %1 %2 %3 0 1 0.5
fc /b "%M%\pt-0-1-1.bin" "%M%\pt-1-1-1.bin" >nul || (echo FAIL: %1 %2 %3: pass_tiles=1 changes pixels& set FAIL=1)
fc /b "%M%\pt-0-1-1.bin" "%M%\pt-0-0.5-1.bin" >nul && (echo FAIL: %1 %2 %3: edge_aa 0.5 gives the same pixels, the A/B proves less& set FAIL=1)
fc /b "%M%\pt-0-1-1.bin" "%M%\pt-0-1-0.5.bin" >nul && (echo FAIL: %1 %2 %3: edge_depth 0.5 gives the same pixels, the A/B proves less& set FAIL=1)
echo %1 with edge_aa_prepass=%2 %3: pass_tiles done
exit /b 0

rem one run: %4 the key, %5 edge_aa, %6 edge_depth (a run off 1 fails the harness's own model, which knows 1 only: not counted)
:ptrun
if exist "%M%\pt-%4-%5-%6.bin" del "%M%\pt-%4-%5-%6.bin"
call :ini "edge_aa=%5" %CE% "edge_depth=%6" %CI% "world_any_size=1" %CS% "crease_flags=1" "edge_aa_prepass=%2" "crease_mask=1" %CD% "pass_tiles=%4"
set OVTEST_DUMP=%M%\pt-%4-%5-%6.bin
set PTR=0
%OVT% %1 %GAME% > "%M%\ptile-out.txt" || set PTR=1
set OVTEST_DUMP=
if not exist "%M%\pt-%4-%5-%6.bin" (echo FAIL: %1 %2 %3: no pixels written with pass_tiles=%4 edge_aa=%5 edge_depth=%6& set FAIL=1& exit /b 0)
if not %5%6==11 exit /b 0
if %PTR%==1 call :outfail "%M%\ptile-out.txt" "%M%\ptile-fail-%1-%2-%3-%4.txt" "%1 with edge_aa_prepass=%2 %3 pass_tiles=%4"
call :clean "%1 %2 %3 %4"
call :sumr "world copies with depth edges [1-9]" "%1 %2 %3 %4: the depth twin was not drawn"
call :sumr "; mask passes [1-9]" "%1 %2 %3 %4: no mask pass recorded"
call :sumr "; products passes [1-9][0-9]*, skipped 0" "%1 %2 %3 %4: no products pass recorded"
if not %4==1 exit /b 0
call :has ", the flag and mask passes reading through group tiles" "%1 %2 %3: the tiles not in the config line"
call :has "crease flags: flag pass made (group tiles)" "%1 %2 %3: no tiled flag pass"
call :hasnot "edge AA pre-pass: products pass made (group tiles)" "%1 %2 %3: the products pass tiled, it should keep its fetches"
call :has "crease mask: mask pass made (group tiles)" "%1 %2 %3: no tiled mask pass"
exit /b 0

rem edge_defer_copy: %1 mode, %2 the extra pass (OVTEST_EXTRA_PASS 0-7, listed in ovtest.cpp worldPass), %3 the key
:skipe
call :world %1
call :ini "edge_aa=1" "edge_depth=1" %CI% "world_any_size=1" %CS% "crease_flags=1" "edge_aa_prepass=1" "crease_mask=1" "edge_defer_copy=%3"
set OVTEST_EXTRA_PASS=%2
%OVT% %1 %GAME% > "%M%\skipe-out.txt" || call :outfail "%M%\skipe-out.txt" "%M%\skipe-fail-%1-%2-%3.txt" "%1 extra pass %2 edge_defer_copy=%3"
set OVTEST_EXTRA_PASS=
call :clean "%1 %2 %3"
call :sumr "world copies with depth edges [1-9]" "%1 %2 %3: the depth twin was not drawn"
if %3==0 goto skipeoff
call :has ", the depth copy recorded late (dropped when the world pass repeats)" "%1 %2 %3: the key not in the config line"
set NC=1
if %2==7 set NC=2
call :sum "; depth copies %NC%;" "%1 %2 %3: not %NC% depth copies"
call :sumr "; copies recorded late [1-9][0-9]*, dropped (the same world pass again) [0-9]*, world copies while a copy waited 0" "%1 %2 %3: no copy recorded late, or a world copy while one waited"
set SOLO=0
if %2==0 set SOLO=1
if %2==6 set SOLO=1
if %2==7 set SOLO=1
if %2==7 call :has "edge_defer_copy: depth copy and its passes recorded before a pass that attaches the world images or a depth" "%1 %2 %3: not recorded before the pass on the other framebuffer"
if %SOLO%==1 call :sum "dropped (the same world pass again) 0," "%1 %2 %3: a copy dropped without a second pass"
if %SOLO%==1 call :has "edge_defer_copy: depth copy and its passes recorded before the end of the command buffer" "%1 %2 %3: not recorded at the end of the command buffer"
if %2==6 call :has "edge_defer_copy: a layout change waited for (layout 3 -> 4)" "%1 %2 %3: the depth's layout change not waited for"
if %SOLO%==0 call :sumr "dropped (the same world pass again) [1-9]" "%1 %2 %3: no copy dropped"
if %SOLO%==0 call :has "edge_defer_copy: a waiting depth copy dropped: the same world pass again" "%1 %2 %3: no log line for the drop"
if %2==3 call :has "edge_defer_copy: a layout change waited for (layout" "%1 %2 %3: the colour copy's barrier not waited for"
call :sum "; products passes %NC%," "%1 %2 %3: not %NC% products passes"
echo %1 extra pass %2 edge_defer_copy=%3 done
exit /b 0
:skipeoff
call :sumnot "copies recorded late" "%1 %2 %3: copies recorded late with the key off"
if %2==1 call :sum "; depth copies 2;" "%1 %2 %3: not two depth copies with the key off"
echo %1 extra pass %2 edge_defer_copy=%3 done
exit /b 0

rem the override line of a run with the built-in defaults (split: findstr strings must stay short)
:defaults
call :has "filter override: ON, targets: smooth #21 set 0 binding 0, smooth #22 set 0 binding 0, smooth #23 set 0 binding 0," "built-in defaults, smooth #21-#23 missing"
call :has " smooth #26 set 0 binding 0, smooth #27 set 0 binding 0, smooth #28 set 0 binding 0, smooth #31 set 0 binding 0;" "built-in defaults, smooth #26-#31 missing"
call :has "; outline #21 #22 #23 #26 #27 #28 #31; soft edges #22" "built-in defaults, outline missing"
call :has " soft edges #22 (depth bias 4 px + 0.002); end bias #22 (0 px + 2e-05 at the near end);" "built-in defaults, soft edges or end bias missing"
call :has " FSR 1 #21 #22 #23 #26 #27 #28 #31 (sprite sharpen 0.25) (wall gauss 0.7); EASU coherence #26 #27 #28 #31;" "built-in defaults, FSR 1 or coherence missing"
call :has "; EASU alpha #23; corner alpha #26 #27 #28; seam marks #21 #22 #26 #27 #28; hole marks #26 #27 #28; upscale (FSR 1 where magnified) #15 (from 1.25x," "built-in defaults, alpha or marks missing"
call :has " #15 (from 1.25x, sharpen 1, soft 0.3, branch, portraits sharpen 0 soft 0.4 on 180x135);" "built-in defaults, upscale missing"
call :has "(gate 0.15), Simoleon from its own outline; UI redraw: known UI pictures drawn from shapes; panel scale" "built-in defaults, the Simoleon missing"
call :has " on 180x135); edge AA 1 along straight edges (coherence 0.6-0.8 energy-weighted, energy 0.0003-0.001) on the world copy (not the UI)" "built-in defaults, edge AA missing"
call :has ", and creases 1 (angle 0.17), depth flags from a compute pass, edge AA products from a compute pass (16-bit), blur weights from a compute pass (16-bit), the flag and mask passes reading through group tiles, the depth copy recorded late" "built-in defaults, creases or the compute passes missing"
call :has ", the depth copy recorded late (dropped when the world pass repeats), the depth copy and its passes left out while the override is off, and seams blended where two marked piece ends meet, and enclosed 1-2 pixel holes filled;" "built-in defaults, late copy, seams or holes missing"
call :has "holes filled; text redraw: from the font outline at the UI scale (1.25-8x, measured per draw)" "built-in defaults, text redraw missing"
call :has "edge_skip_1x: the world edge filters are skipped where the game draws at 1x" "built-in defaults, edge_skip_1x missing"
call :has "sprite cache: #21 #22 #26 copies per texture (16-bit colour)" "built-in defaults, sprite_cache missing"
call :has "drawn from shapes; panel scale: small UI targets rendered at the UI scale (reticulayer.ini, Ctrl+F11 toggles)" "built-in defaults, panel scale missing"
call :has "upscale: #15 from 1.25x: premultiplied created" "no upscale twin"
call :has "world: #15 patched, module created (edge AA 1, energy-weighted;" "no world edge AA module"
exit /b 0
