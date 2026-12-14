@echo off
rem Runs ovtest.exe against a copy of out\reticulayer.dll in out\test-layer (never the installed game copy).
setlocal
cd /d "%~dp0"
rem the game's shaders are not in the repository: extracted once from Sims.exe (SIMS_EXE, else the one a folder up)
if not exist out\ovtest.exe (echo Run build.bat first& exit /b 1)
if not defined SIMS_EXE set SIMS_EXE=..\Sims.exe
if not exist test\shader_15.spv out\ovtest.exe extract "%SIMS_EXE%" test || (echo The tests need the game's shaders: set SIMS_EXE to the Sims.exe of The Sims Legacy Collection& exit /b 1)
set M=%~dp0out\test-layer
if not exist "%M%" mkdir "%M%"
rem clear this suite's dumps and failure copies from an earlier run (a stale *-fail-*.txt would look like a current failure)
del /q "%M%\pprep-fail-*.txt" "%M%\cmask-fail-*.txt" "%M%\offskip-fail-*.txt" "%M%\ptile-fail-*.txt" "%M%\skipe-fail-*.txt" "%M%\os-*.bin*" "%M%\pt-*.bin" 2>nul
copy /y out\reticulayer.dll "%M%\" >nul || exit /b 1
copy /y test\VkLayer_reticulayer_test.json "%M%\" >nul || exit /b 1
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
set FAIL=0
set SPV=test\shader_16.spv test\shader_15.spv
set GAME=test\shader_29.spv test\shader_21.spv test\shader_30.spv test\shader_26.spv test\shader_22.spv test\shader_27.spv test\shader_28.spv test\shader_32.spv test\shader_31.spv test\shader_23.spv
echo === smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0 (patched shaders)
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0)
out\ovtest.exe "%M%" %SPV% smooth %GAME% || set FAIL=1
findstr /c:"smooth: patched #21" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #21 was not patched& set FAIL=1)
findstr /c:"frag #21 sets=1 (smooth twin created)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no #21 twin pipeline& set FAIL=1)
for %%S in (21 22 26 27 28 31) do findstr /c:"smooth: patched #%%S" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S was not patched& set FAIL=1)
for %%S in (21 22 26 27 28 31) do findstr /r /c:"frag #%%S sets=[0-9] (smooth twin created)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no #%%S twin pipeline& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === smooth + outline=15 21 22 26 27 28 31 (smoother outlines)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 26 27 28 31)
out\ovtest.exe "%M%" %SPV% outline %GAME% || set FAIL=1
for %%S in (15 21 22 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S has no outline& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: outline not applied& set FAIL=1)
echo === smooth + outline + soften=15 22 (soft edges)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=21 26 27 28 31& echo soften=15 22& echo soft_bias=4 0.002)
out\ovtest.exe "%M%" %SPV% soften %GAME% || set FAIL=1
rem #22 writes gl_FragDepth and gets the depth bias; #15 has no depth write to bias
findstr /r /c:"smooth: patched #22, .* module created, outline, soft edges, depth bias$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no soft edges with depth bias& set FAIL=1)
findstr /r /c:"smooth: patched #15, .* module created, outline, soft edges, depth bias NOT applied" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #15 has no soft edges& set FAIL=1)
for %%S in (21 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S has no outline& set FAIL=1)
findstr /c:"outline NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: outline not applied& set FAIL=1)
echo === smooth + outline + endbias=22 near (the near end column of each quad stores its depth farther)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 26 27 28 31& echo endbias=22& echo end_bias=4 0.002)
out\ovtest.exe "%M%" %SPV% endnear %GAME% || set FAIL=1
findstr /r /c:"smooth: patched #22, .* module created, outline, end bias$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no end bias& set FAIL=1)
echo === smooth + outline + fsr (FSR 1 EASU + sharpen; #23 too)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (21 22 23 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S is not FSR 1& set FAIL=1)
findstr /r /c:"frag #23 sets=[0-9] (smooth twin created)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no #23 twin pipeline& set FAIL=1)
echo === smooth + outline + soften + fsr (the game setup with FSR 1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=21 26 27 28 31& echo soften=15 22& echo soft_bias=4 0.002& echo fsr=15 21 22 26 27 28 31)
out\ovtest.exe "%M%" %SPV% soften %GAME% || set FAIL=1
findstr /r /c:"smooth: patched #22, .* module created, outline, soft edges, depth bias, FSR 1$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 is not soft + FSR 1& set FAIL=1)
echo === smooth + outline + soften + fsr + wall_gauss=0.7 (built in: the soft-edge cut over the 12 taps with Gauss weights, bilinear at isolated texels)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=21 26 27 28 31& echo soften=15 22& echo soft_bias=4 0.002& echo fsr=15 21 22 26 27 28 31& echo wall_gauss=0.7)
out\ovtest.exe "%M%" %SPV% soften %GAME% || set FAIL=1
findstr /r /c:"smooth: patched #22, .* module created, outline, soft edges, depth bias, FSR 1, wall gauss$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no wall gauss& set FAIL=1)
for %%S in (21 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S is not plain outline + FSR 1& set FAIL=1)
findstr /c:"(wall gauss 0.7)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: wall gauss missing from the config line& set FAIL=1)
echo === smooth + outline + fsr + fsr_coherence
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo fsr_coherence=15 21 22 23 26 27 28 31)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (15 21 22 23 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1, coherence$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S lacks coherence& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === smooth + outline + fsr + fsr_alpha (EASU alpha for the #23 bubble icons)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo fsr_alpha=15 23)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (15 23) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1, EASU alpha$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S lacks EASU alpha& set FAIL=1)
for %%S in (21 22 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S changed by fsr_alpha& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === smooth + outline + corner_alpha (alpha from the kept corners, bilinear path)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 26 27 28 31& echo corner_alpha=15 26 27 28)
out\ovtest.exe "%M%" %SPV% outline %GAME% || set FAIL=1
for %%S in (15 26 27 28) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, corner alpha$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S lacks corner alpha& set FAIL=1)
for %%S in (21 22 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S changed by corner_alpha& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === smooth + outline + fsr + fsr_alpha=23 + corner_alpha (the object setup; #23 keeps EASU alpha)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo fsr_alpha=23& echo corner_alpha=15 23 26 27 28)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (15 26 27 28) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1, corner alpha$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S lacks corner alpha with FSR 1& set FAIL=1)
findstr /r /c:"smooth: patched #23, .* module created, outline, FSR 1, EASU alpha$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #23 lost EASU alpha& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === smooth + outline + fsr + sprite_sharp=0.25 (built in: the sharpen after EASU on the sprite shaders)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 26 27 28 31& echo fsr=15 21 22 26 27 28 31& echo sprite_sharp=0.25)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (15 21 22 26 27 28 31) do findstr /r /c:"smooth: patched #%%S, .* module created, outline, FSR 1, sharpen$" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S lacks the sprite sharpen& set FAIL=1)
findstr /c:"(sprite sharpen 0.25)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: sprite sharpen not in the config line& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === edge_aa (smoothing along straight edges on the world copy; any size)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% || set FAIL=1
findstr /c:"world: #15 patched, module created (edge AA 1;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #15 has no edge AA module& set FAIL=1)
findstr /c:"; edge AA 1 along straight edges (coherence 0.6-0.8, energy 0.0003-0.001) on the world copy (not the UI)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: edge AA not in the config line& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === edge_skip_1x (no text measured at 1x here: the scale is unknown, so edge_aa must still run and pass)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo world_any_size=1& echo edge_skip_1x=1)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% || set FAIL=1
findstr /c:"edge_skip_1x: the world edge filters are skipped where the game draws at 1x" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: edge_skip_1x not read& set FAIL=1)
findstr /c:"world copies keep the game's pipeline" "%M%\reticulayer\reticulayer.log" && (echo FAIL: edge_skip_1x skipped without a measured 1x scale& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === edge_aa_energy (edge_aa's coherence and direction from the energy-weighted tensor; the model must differ from the plain one)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_aa_energy=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% || set FAIL=1
findstr /c:"world: #15 patched, module created (edge AA 1, energy-weighted;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #15 has no energy-weighted edge AA module& set FAIL=1)
findstr /c:"; edge AA 1 along straight edges (coherence 0.6-0.8 energy-weighted, energy 0.0003-0.001)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: energy weighting not in the config line& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
rem with edge_depth: the depth twin carries the same edge AA part
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_aa_energy=1& echo edge_depth=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgedepth %GAME% || set FAIL=1
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no depth twin with energy weighting& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === edge_depth (edge_aa plus the depth-edge blur: a world pass with a depth attachment, then the copy)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgedepth %GAME% || set FAIL=1
findstr /c:", plus depth edges 1 (step 0.002, coherence 0.4-0.7, along 5 px)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: depth edges not in the config line& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no depth twin& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1, flat areas skipped," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: depth twin without the early exit for flat areas& set FAIL=1)
findstr /c:"edge depth: copy of the world depth I" "%M%\reticulayer\reticulayer.log" | findstr /c:" made" >nul || (echo FAIL: no depth copy made& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_depth=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% nearest %GAME% >nul
findstr /c:"edge depth" "%M%\reticulayer\reticulayer.log" && (echo FAIL: edge_depth without edge_aa must stay off& set FAIL=1)
echo === edge_crease (edge_depth plus the crease pass: the depth uploaded with a vertical crease, angle 0)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& echo edge_crease=1 0& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgecrease %GAME% || set FAIL=1
findstr /c:", along 5 px), and creases 1 (angle 0)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: creases not in the config line& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1, with creases," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no depth twin with creases& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_crease=1& echo world_any_size=1)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% >nul
findstr /c:"creases" "%M%\reticulayer\reticulayer.log" && (echo FAIL: edge_crease without edge_depth must stay off& set FAIL=1)
echo === seam_blend (sprites mark their pieces' ends in the alpha, by dual-source blending; the world copy blends where an R run meets an L run)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& echo edge_crease=1 0& echo world_any_size=1& echo seam_blend=22 26 27 28)
out\ovtest.exe "%M%" %SPV% edgeseam %GAME% || set FAIL=1
findstr /c:", and creases 1 (angle 0), and seams blended where two marked piece ends meet" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: seam blend not in the config line& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1, with creases, seam blend," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no depth twin with the seam blend& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
rem the sprites: marks with outline (opaque piece-end pixels store alpha 254 / 253; pass 15 checks them, the other passes read them as 255)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo edge_aa=1& echo edge_depth=1& echo seam_blend=21 22 26 27 28)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (22 26 27 28) do findstr /r /c:"smooth: patched #%%S, .* module created, outline.*, seam marks" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S has no seam marks& set FAIL=1)
findstr /r /c:"vert #29 frag #22 .*(smooth twin created, dual-source blend)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no dual-source twin pipeline& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo outline=26& echo edge_aa=1& echo world_any_size=1& echo seam_blend=26)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% >nul
findstr /c:"seam blend NOT applied (needs edge_depth)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: seam_blend without edge_depth must say so& set FAIL=1)
findstr /c:", seam marks" "%M%\reticulayer\reticulayer.log" && (echo FAIL: seam marks without edge_depth must stay off& set FAIL=1)
echo === hole_fill (magnified opaque sprite pixels mark their alpha 252; the world copy fills 1-2 pixel holes the marks and depth enclose)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& echo edge_crease=1 0& echo world_any_size=1& echo seam_blend=22 26 27 28& echo hole_fill=22 26 27 28)
out\ovtest.exe "%M%" %SPV% edgehole %GAME% || set FAIL=1
findstr /c:", and seams blended where two marked piece ends meet, and enclosed 1-2 pixel holes filled" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: hole fill not in the config line& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1, with creases, seam blend, hole fill," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no depth twin with the hole fill& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === crease_flags (the depth flags from a compute pass after each depth copy; the world copy reads them: the same pixels)
out\ovtest.exe "%M%" %SPV% depthflags || set FAIL=1
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :cflags %%T || set FAIL=1
echo === edge_aa_prepass (edge_aa's Sobel products from a compute pass on the world image; the world copy reads them: the same pixels)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :pprep %%T 1 flags || set FAIL=1
call :pprep edgedepth 1 energy || set FAIL=1
call :pprep edgedepth 1 noflags || set FAIL=1
echo === crease_mask (the blur branches, weights and directions from a compute pass after the flag pass; the same pixels)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :cmask %%T 1 pp || set FAIL=1
call :cmask edgehole 1 nopp || set FAIL=1
call :cmask edgedepth 1 nopp || set FAIL=1
echo === edge_off_skip (the depth copy and its passes left out while the override is off; the same pixels off and on)
for %%T in (edgedepth edgehole) do call :offskip %%T || set FAIL=1
echo === pass_tiles (the flag and mask passes read through group-shared tiles; the same flags and pixels, byte for byte)
set OVTEST_TILES=1
out\ovtest.exe "%M%" %SPV% depthflags > "%M%\ptile-flags.txt" || (findstr /c:"FAIL" "%M%\ptile-flags.txt"& echo FAIL: depthflags with group tiles& set FAIL=1)
set OVTEST_TILES=
findstr /c:"flag module with group tiles" "%M%\ptile-flags.txt" >nul || (echo FAIL: depthflags did not build the tiled module& set FAIL=1)
for %%T in (edgedepth edgecrease edgeseam edgehole) do call :ptile %%T 1 plain || set FAIL=1
call :ptile edgedepth 1 energy || set FAIL=1
call :ptile edgehole 1 defer || set FAIL=1
rem built in: the defaults alone give the tiled passes
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=1& echo world_any_size=1)
rem (the run's own model knows the keys of its mode only, not the whole built-in setup: its result is not counted here)
out\ovtest.exe "%M%" %SPV% edgehole %GAME% > "%M%\ptile-out.txt"
findstr /c:"crease flags: flag pass made (group tiles)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the defaults: no tiled flag pass& set FAIL=1)
findstr /c:"crease mask: mask pass made (group tiles)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the defaults: no tiled mask pass& set FAIL=1)
echo pass_tiles built in: checked
findstr /c:", the depth copy and its passes left out while the override is off" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the defaults: edge_off_skip not on& set FAIL=1)
echo edge_off_skip built in: checked
echo === edge_defer_copy (the depth copy recorded late: dropped when the world pass begins again in the same command buffer; the same pixels)
call :skipe edgecrease 0 1 || set FAIL=1
call :skipe edgehole 0 1 || set FAIL=1
call :skipe edgecrease 1 1 || set FAIL=1
call :skipe edgehole 1 1 || set FAIL=1
call :skipe edgecrease 2 1 || set FAIL=1
call :skipe edgecrease 1 0 || set FAIL=1
call :skipe edgecrease 3 1 || set FAIL=1
call :skipe edgehole 3 1 || set FAIL=1
call :skipe edgecrease 3 0 || set FAIL=1
call :skipe edgecrease 4 1 || set FAIL=1
call :skipe edgecrease 5 1 || set FAIL=1
call :skipe edgecrease 6 1 || set FAIL=1
call :skipe edgecrease 7 1 || set FAIL=1
rem the sprites: hole marks with outline (pass 15 checks them, the other passes read them as 255)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo edge_aa=1& echo edge_depth=1& echo seam_blend=21 22 26 27 28& echo hole_fill=22 26 27 28)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (22 26 27 28) do findstr /r /c:"smooth: patched #%%S, .* module created, outline.*, seam marks, hole marks" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S has no hole marks& set FAIL=1)
findstr /r /c:"vert #29 frag #22 .*(smooth twin created, dual-source blend)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no dual-source twin pipeline& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: an option was not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
rem hole marks alone (no seam_blend list): the dual-source twin still comes, the marks still go in
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo smooth=15:0.0 21:0.0 22:0.0 23:0.0 26:0.0 27:0.0 28:0.0 31:0.0& echo outline=15 21 22 23 26 27 28 31& echo fsr=15 21 22 23 26 27 28 31& echo edge_aa=1& echo edge_depth=1& echo hole_fill=22 26 27 28)
out\ovtest.exe "%M%" %SPV% fsr %GAME% || set FAIL=1
for %%S in (22 26 27 28) do findstr /r /c:"smooth: patched #%%S, .* module created, outline.*, hole marks" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #%%S has no hole marks without seam_blend& set FAIL=1)
findstr /c:", seam marks" "%M%\reticulayer\reticulayer.log" && (echo FAIL: seam marks without seam_blend& set FAIL=1)
findstr /r /c:"vert #29 frag #22 .*(smooth twin created, dual-source blend)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: #22 has no dual-source twin pipeline with hole marks alone& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo outline=26& echo edge_aa=1& echo world_any_size=1& echo hole_fill=26)
out\ovtest.exe "%M%" %SPV% edgeaa %GAME% >nul
findstr /c:"hole fill NOT applied (needs edge_depth)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: hole_fill without edge_depth must say so& set FAIL=1)
findstr /c:", hole marks" "%M%\reticulayer\reticulayer.log" && (echo FAIL: hole marks without edge_depth must stay off& set FAIL=1)
echo === upscale=15 (FSR 1 EASU on magnified 2D draws, colour key left out of the colour)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"upscale: #15 from 1.25x: premultiplied created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no premultiplied upscale twin& set FAIL=1)
findstr /c:", straight created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no straight upscale twin& set FAIL=1)
findstr /c:"(smooth twin created, straight alpha)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no straight-alpha pipeline twin& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_branch=1 (the filter skipped where not magnified: the same checks, 1:1 and minified rows exact)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_branch=1)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"upscale: #15 from 1.25x: premultiplied created, branch" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no premultiplied upscale twin with the branch& set FAIL=1)
findstr /c:", straight created, branch" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no straight upscale twin with the branch& set FAIL=1)
findstr /c:"#15 (from 1.25x, branch)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: upscale_branch not in the config line& set FAIL=1)
findstr /c:"FAILED" /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_sharp=1 + upscale_text_atlas=8 1 (the 8x5 test texture counts as a font atlas: without a twin it takes the plain upscale twin)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 1)
out\ovtest.exe "%M%" %SPV% upscale %GAME% > "%M%\atlas-out.txt" || set FAIL=1
type "%M%\atlas-out.txt" | findstr /c:"FAIL" /c:"glyph:"
findstr /c:"glyph: font atlas without a twin, plain upscale twin" "%M%\atlas-out.txt" >nul || (echo FAIL: the font-atlas glyph was not checked& set FAIL=1)
findstr /c:"#15 (from 1.25x, sharpen 1)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: upscale config line changed& set FAIL=1)
findstr /r /c:"text draws [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: the font atlas was not counted as text& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_sharp=1 + upscale_soft=0.4 (edges moved towards bilinear)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_soft=0.4)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"#15 (from 1.25x, sharpen 1, soft 0.4)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: soft not in the config line& set FAIL=1)
findstr /c:"premultiplied created, soft (" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no premultiplied soft twin& set FAIL=1)
findstr /c:"straight created, soft (" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no straight soft twin& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: soft not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === text_redraw=copy (debug: font atlases read through nearest twins at the scale measured per draw, with the game's pipeline: rows exactly nearest)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 1& echo text_redraw=copy)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"text redraw: copy (debug) at the UI scale (1.25-8x, measured per draw)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: text_redraw config text& set FAIL=1)
for %%S in ("2x made, 16x10" "2.5x made, 20x13" "3x made, 24x15" "8x made, 64x40") do findstr /c:"text redraw: twin of I" "%M%\reticulayer\reticulayer.log" | findstr /c:" 8x5 at %%~S (copy)" >nul || (echo FAIL: no twin of the 8x5 atlas at %%~S& set FAIL=1)
findstr /r /c:" 8x5 at [4-7]x made" "%M%\reticulayer\reticulayer.log" && (echo FAIL: a twin at a scale never drawn& set FAIL=1)
findstr /r /c:"draws through a twin [1-9][0-9]* (2x [1-9][0-9]*, 2.5x [1-9][0-9]*, 3x [1-9][0-9]*, 8x [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: draws through twins not at 2x, 2.5x, 3x and 8x only& set FAIL=1)
findstr /c:"text draws by measured scale: " "%M%\reticulayer\reticulayer_summary.txt" | findstr /c:" 1.00x " | findstr /c:" 2.50x " >nul || (echo FAIL: 1x and 2.5x text draws not measured& set FAIL=1)
findstr /c:"text drawn at 2.50x" "%M%\reticulayer\reticulayer.log" | findstr /c:"twins at that scale" >nul || (echo FAIL: no 2.5x twin note& set FAIL=1)
findstr /c:"text drawn at 1.00x" "%M%\reticulayer\reticulayer.log" | findstr /c:"not magnified" >nul || (echo FAIL: no 1x note& set FAIL=1)
findstr /c:"twin FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: a twin was not made& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === text_redraw=copy + upscale_text_atlas=8 2 + text_redraw_atlas=1 (a big font: outside the font-atlas rule, a redraw candidate; once its twin exists its draws are text)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 2& echo text_redraw=copy& echo text_redraw_atlas=1)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"text redraw: copy (debug) at the UI scale (1.25-8x, measured per draw), atlases from 1:1 tried" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: text_redraw_atlas config text& set FAIL=1)
for %%S in ("2x made, 16x10" "2.5x made, 20x13" "3x made, 24x15" "8x made, 64x40") do findstr /c:"text redraw: twin of I" "%M%\reticulayer\reticulayer.log" | findstr /c:" 8x5 at %%~S (copy)" >nul || (echo FAIL: no twin of the big-font atlas at %%~S& set FAIL=1)
findstr /r /c:"draws through a twin [1-9][0-9]* (2x [1-9][0-9]*, 2.5x [1-9][0-9]*, 3x [1-9][0-9]*, 8x [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: big-font draws not through twins at 2x, 2.5x, 3x and 8x& set FAIL=1)
findstr /r /c:"big-font text draws (atlases outside the font-atlas rule) [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: no big-font text draws& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === text_redraw=copy + upscale_text_atlas=8 2 (the 8x5 atlas is 1.6:1, under the 4:1 candidate rule: no twin, no text draws)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 2& echo text_redraw=copy)
rem ovtest expects redrawn rows whenever text_redraw is on: here there must be none, so only the log counts
out\ovtest.exe "%M%" %SPV% upscale %GAME% >nul
findstr /c:"text redraw: twin of" "%M%\reticulayer\reticulayer.log" && (echo FAIL: a twin of an atlas outside both rules& set FAIL=1)
findstr /c:"big-font text draws (atlases outside the font-atlas rule) 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: big-font text draws without a candidate& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === text_redraw=1 without the game's fonts (the atlas is not redrawn: no twin, the plain upscale twin)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 1& echo text_redraw=1& echo text_redraw_gate=0.2)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"text redraw: Comic Sans MS at the UI scale (1.25-8x, measured per draw) (gate 0.2)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: text_redraw=1 config text& set FAIL=1)
findstr /c:"not redrawn (UIGraphics.far not found, " "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no fallback message& set FAIL=1)
findstr /c:"text redraw: twin of" "%M%\reticulayer\reticulayer.log" && (echo FAIL: a twin without fonts& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
findstr /c:"Simoleon" "%M%\reticulayer\reticulayer.log" && (echo FAIL: the Simoleon with defaults=0 and no text_redraw_simoleon& set FAIL=1)
echo === text_redraw=1 + text_redraw_simoleon=1 (the config line; the glyph itself: trtest below)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_text_atlas=8 1& echo text_redraw=1& echo text_redraw_simoleon=1)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"measured per draw) (gate 0.15), Simoleon from the embedded font's U+E000" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: text_redraw_simoleon=1 not in the config line& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_soft=0.4 + upscale_text_atlas=8 1 (a font atlas without a twin: the plain upscale twin with soft)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_soft=0.4& echo upscale_text_atlas=8 1)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:"#15 (from 1.25x, sharpen 1, soft 0.4)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: soft not in the config line& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: soft not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_portraits=0 0.2 8x5 180x135 + upscale_text_atlas=8 1 (the 8x5 texture takes the portrait twin: no sharpen, soft 0.2, before the text rule)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_soft=0.4& echo upscale_text_atlas=8 1& echo upscale_portraits=0 0.2 8x5 180x135)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:", portraits sharpen 0 soft 0.2 on 8x5 180x135)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: portraits not in the config line& set FAIL=1)
findstr /c:"premultiplied created, soft (" "%M%\reticulayer\reticulayer.log" | findstr /c:"upscale portraits:" >nul || (echo FAIL: no premultiplied portrait twin with soft& set FAIL=1)
findstr /r /c:"upscale portraits: P[0-9]* twin created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no portrait pipeline twin& set FAIL=1)
findstr /c:"NOT applied" "%M%\reticulayer\reticulayer.log" && (echo FAIL: soft or text not applied& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === upscale=15 + upscale_portraits=0 0.2 9x5 (a size 1 px off: the 8x5 texture keeps the plain twin, sharpen 1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo upscale=15& echo upscale_sharp=1& echo upscale_portraits=0 0.2 9x5)
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
findstr /c:", portraits sharpen 0 soft 0.2 on 9x5)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: portraits not in the config line& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale=4 + panel_scale_skip=64x3 (a 16x10 panel target drawn into its twin at 4x and read from it 1:1)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo panel_scale=4& echo panel_scale_skip=64x3)
out\ovtest.exe "%M%" %SPV% panel %GAME% || set FAIL=1
findstr /c:"panel scale: small UI targets rendered at 4x (forced) (not 64x3)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: panel_scale config text& set FAIL=1)
findstr /c:"framebuffer (I" "%M%\reticulayer\reticulayer.log" | findstr /c:"gets a twin at 4x, 64x40" >nul || (echo FAIL: no 4x twin of the 16x10 panel& set FAIL=1)
findstr /c:"64x3 framebuffer" "%M%\reticulayer\reticulayer.log" | findstr /c:"panel scale:" && (echo FAIL: the skipped target was considered& set FAIL=1)
findstr /c:"a twin at 4x is read at 4.00x (4.000 x 0.000) into 64x3" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the twin read not measured 1:1& set FAIL=1)
findstr /r /c:"passes into twins 2, reads of twins 6 (0 not at the twin's scale, 0 left on the game image)" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel summary counts& set FAIL=1)
findstr /c:"twins read by other shaders than #15 0, draws with a fixed viewport in twin passes 0, twins that failed 0," "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel summary, foreign or failed& set FAIL=1)
findstr /c:"framebuffers left at 1x 0, twins dropped 0, transfers on panels with a twin 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel summary, refused, dropped or transfers& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale=2.5 + panel_scale_skip=64x3 (a fractional twin, 40x25: the quad's edge at 13.75 twin pixels, 14 drawn, read back as 22 coloured target pixels; 13 would give 21)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo panel_scale=2.5& echo panel_scale_skip=64x3)
out\ovtest.exe "%M%" %SPV% panel %GAME% || set FAIL=1
findstr /c:"panel scale: small UI targets rendered at 2.5x (forced) (not 64x3)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: fractional panel_scale config text& set FAIL=1)
findstr /c:"framebuffer (I" "%M%\reticulayer\reticulayer.log" | findstr /c:"gets a twin at 2.5x, 40x25" >nul || (echo FAIL: no 2.5x twin of the 16x10 panel& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale=4 + a panel with a depth (as the game's event inset: the depth cleared with vkCmdClearDepthStencilImage, loaded in the pass, a depth-tested draw)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo panel_scale=4& echo panel_scale_skip=64x3)
set OVTEST_PANEL_DEPTH=1
out\ovtest.exe "%M%" %SPV% panel %GAME% || set FAIL=1
set OVTEST_PANEL_DEPTH=
findstr /c:"panel scale: a depth clear repeated on a twin (a panel drawn with depth)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the depth clear not repeated on the twin& set FAIL=1)
findstr /c:"transfers on panels with a twin 0, clears repeated on twins (colour 2, depth 2);" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel depth, clear counts& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale=4 + 100 panels made, drawn and destroyed with no present (as the first-launch expansion import): their twins freed once the GPU has finished their submits
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo panel_scale=4& echo panel_scale_skip=64x3)
set OVTEST_PANEL_CHURN=1
out\ovtest.exe "%M%" %SPV% panel %GAME% || set FAIL=1
set OVTEST_PANEL_CHURN=
findstr /c:"twins of destroyed panels freed once the GPU had finished their submits 98 (3 waiting)" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: destroyed panels' twins not freed after their GPU work& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale=4 + the panel copied to a buffer (as the game saving a lot or Sim picture): the twin scaled into it first, 5 coloured pixels per row
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo panel_scale=4& echo panel_scale_skip=64x3)
set OVTEST_PANEL_READBACK=1
out\ovtest.exe "%M%" %SPV% panel %GAME% || set FAIL=1
set OVTEST_PANEL_READBACK=
findstr /c:"transfers on panels with a twin 0," "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel readback counted as a transfer the twin misses& set FAIL=1)
findstr /c:"read-backs of panels with the twin scaled into them first 1" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: panel readback not scaled from the twin& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === panel_scale off (the same test without it: the panel at 1x, 20 coloured pixels, so the run must fail)
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1)
out\ovtest.exe "%M%" %SPV% panel %GAME% >nul && (echo FAIL: the panel test passes without panel_scale: it does not see the twin& set FAIL=1)
echo === panel_scale=4 + enabled=0 (the override off turns panel_scale off too: no twin, so the run must fail)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=0& echo panel_scale=4)
out\ovtest.exe "%M%" %SPV% panel %GAME% >nul && (echo FAIL: panel_scale with enabled=0& set FAIL=1)
findstr /c:"gets a twin at" "%M%\reticulayer\reticulayer.log" && (echo FAIL: a panel twin with enabled=0& set FAIL=1)
echo === sprite_cache (built in: #26 copies per texture; the built-in setup: frames B and C read the copies, they must match frame A on the twin)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo enabled=1& echo sprite_cache=1)
out\ovtest.exe "%M%" %SPV% spcache %GAME% || set FAIL=1
findstr /c:"sprite cache: #26 copies per texture (16-bit colour)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: sprite_cache not in the log& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === crt=1 + crt_any_target=1 (the CRT on a 3-row target: scanlines every 2 px, 3 px grille)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo crt=1& echo crt_any_target=1)
out\ovtest.exe "%M%" %SPV% crt %GAME% || set FAIL=1
findstr /c:"crt: #15 modules: period 2 created, period 3 created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no CRT modules& set FAIL=1)
findstr /r /c:"crt: P[0-9]* twin (period 3) created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no CRT twin& set FAIL=1)
findstr /c:"crt: first draw with the CRT twin, scanlines every 2 px, into 64x3" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the CRT twin was not drawn with period 2& set FAIL=1)
findstr /c:"; CRT (scanlines every 2-3 px by screen height, 3 px aperture grille) on the screen (TEST: any target)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: CRT not in the config line& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: see reticulayer.log& set FAIL=1)
echo === crt=3 + crt_any_target=1 (period 3 forced, as at 2160 lines)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo crt=3& echo crt_any_target=1)
out\ovtest.exe "%M%" %SPV% crt %GAME% || set FAIL=1
findstr /c:"crt: first draw with the CRT twin, scanlines every 3 px, into 64x3" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: the CRT twin was not drawn with period 3& set FAIL=1)
echo === crt=1 alone (not the swapchain: the copy stays unchanged)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo crt=1)
out\ovtest.exe "%M%" %SPV% crt %GAME% || set FAIL=1
findstr /c:"crt: first draw" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: the CRT twin drew into a target that is not the swapchain& set FAIL=1)
echo === crt=1 + crt_any_target=1 + enabled=0 (the override off: no CRT)
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=0& echo crt=1& echo crt_any_target=1)
out\ovtest.exe "%M%" %SPV% crt %GAME% || set FAIL=1
echo === override off (enabled=0)
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=0& echo smooth=15:0.0)
out\ovtest.exe "%M%" %SPV% nearest %GAME% || set FAIL=1
echo === defaults=0 and nothing else (no filter)
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0)
out\ovtest.exe "%M%" %SPV% nearest %GAME% || set FAIL=1
echo === no ini: the built-in defaults (the confirmed setup, upscale=15 included)
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
del "%M%\reticulayer.ini"
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
call :defaults || set FAIL=1
echo === the shipped reticulayer.ini (every setting commented out), read as the game reads it: the built-in defaults
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
copy /y reticulayer.ini "%M%\" >nul || set FAIL=1
set RETICULAYER_GAME_INI=1
out\ovtest.exe "%M%" %SPV% upscale %GAME% || set FAIL=1
set RETICULAYER_GAME_INI=
call :defaults || set FAIL=1
echo === the game's [filter]: keys only switch features (values are not read, 0 turns off), and [test] is not read
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
> "%M%\reticulayer.ini" (echo [filter]& echo smooth=15:0.0& echo edge_aa=1 0.1 0.2 0.0001 0.002& echo upscale_soft=2& echo edge_crease=0& echo world_any_size=1& echo hide=26& echo crt=on& echo crt_any_target=1& echo [test]& echo outline=0& echo defaults=0)
set RETICULAYER_GAME_INI=1
out\ovtest.exe "%M%" %SPV% nearest >nul
set RETICULAYER_GAME_INI=
findstr /c:"smooth #21 set 0 binding 0" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: game ini: not the built-in smooth list& set FAIL=1)
findstr /c:"smooth #15" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: game ini: smooth= list read& set FAIL=1)
findstr /c:"; outline #21 #22 #23 #26 #27 #28 #31" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: game ini: [test] read, or outline not built in& set FAIL=1)
findstr /c:"edge AA 1 along straight edges (coherence 0.6-0.8" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: game ini: edge_aa values read& set FAIL=1)
findstr /c:"soft 0.3" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: game ini: upscale_soft value read& set FAIL=1)
findstr /c:"and creases" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: game ini: edge_crease=0 did not turn creases off& set FAIL=1)
findstr /c:"TEST: any size" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: game ini: world_any_size read& set FAIL=1)
findstr /c:"DEBUG hide" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: game ini: hide read& set FAIL=1)
findstr /c:"; CRT (scanlines every 2-3 px by screen height" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: game ini: crt=on not read& set FAIL=1)
findstr /c:"TEST: any target" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: game ini: crt_any_target read& set FAIL=1)
echo === text redraw self-test (needs the game's UIGraphics\UIGraphics.far one folder up; skipped without it)
if exist "..\UIGraphics\UIGraphics.far" (out\trtest.exe "..\UIGraphics\UIGraphics.far" selftest || set FAIL=1) else echo skipped: no UIGraphics.far
echo === the Simoleon with the installed Comic Sans MS (no U+E000 there: the game's sign must be left alone)
if exist "..\UIGraphics\UIGraphics.far" (out\trtest.exe "..\UIGraphics\UIGraphics.far" simoleon-installed || set FAIL=1) else echo skipped: no UIGraphics.far
echo === read_ahead and fast_sprites (proxy): reads and seeks through the window against the system; the check against the game's sprite conversion; the search for the patched code
out\ratest.exe || set FAIL=1
goto :done
rem every label below is written twice: cmd's label scan in this LF file can miss one of them (call position dependent)
:cflags
:cflags
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
set CI=echo edge_crease=1 0
if %1==edgedepth set CI=echo edge_crease=0
set CS=echo.
if %1==edgeseam set CS=echo seam_blend=22 26 27 28
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& %CI%& echo world_any_size=1& %CS%& echo crease_flags=1)
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\cflags-out.txt" || (findstr /c:"FAIL" "%M%\cflags-out.txt"& echo FAIL: %1 with crease_flags=1& set FAIL=1)
findstr /c:", depth flags from a compute pass" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1: crease flags not in the config line& set FAIL=1)
findstr /c:"crease flags: flag pass made" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1: no flag pass& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1,.* flags read, fnv" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1: the depth twin does not read the flags& set FAIL=1)
findstr /r /c:"; flag passes [1-9][0-9]*, skipped (the game's compute state in the command buffer) 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1: no flag pass recorded& set FAIL=1)
findstr /r /c:"world copies with depth edges [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1: the depth twin was not drawn& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1: see reticulayer.log& set FAIL=1)
echo %1 with crease_flags=1 done
exit /b 0
:pprep
:pprep
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
set CI=echo edge_crease=1 0
if %1==edgedepth set CI=echo edge_crease=0
set CS=echo.
if %1==edgeseam set CS=echo seam_blend=22 26 27 28
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
set CF=echo crease_flags=1
if %3==noflags set CF=echo crease_flags=0
set CE=echo edge_aa_energy=0
if %3==energy set CE=echo edge_aa_energy=1
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& %CE%& echo edge_depth=1& %CI%& echo world_any_size=1& %CS%& %CF%& echo edge_aa_prepass=%2)
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\pprep-out.txt" || (copy /y "%M%\pprep-out.txt" "%M%\pprep-fail-%1-%2-%3.txt" >nul& findstr /c:"FAIL" "%M%\pprep-out.txt"& echo FAIL: %1 with edge_aa_prepass=%2 %3& set FAIL=1)
findstr /c:", edge AA products from a compute pass (16-bit)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the pre-pass not in the config line& set FAIL=1)
findstr /c:"edge AA pre-pass: products pass made" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: no products pass& set FAIL=1)
findstr /c:": products pass ready" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the products pass has no world image& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1,.* products read, fnv" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the depth twin does not read the products& set FAIL=1)
findstr /r /c:"; products passes [1-9][0-9]*, skipped 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: no products pass recorded& set FAIL=1)
findstr /r /c:"world copies with depth edges [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: the depth twin was not drawn& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1 %2 %3: see reticulayer.log& set FAIL=1)
echo %1 with edge_aa_prepass=%2 %3 done
exit /b 0
:cmask
:cmask
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
set CI=echo edge_crease=1 0
if %1==edgedepth set CI=echo edge_crease=0
set CS=echo.
if %1==edgeseam set CS=echo seam_blend=22 26 27 28
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
set CP=echo edge_aa_prepass=1
if %3==nopp set CP=echo edge_aa_prepass=0
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& %CI%& echo world_any_size=1& %CS%& echo crease_flags=1& %CP%& echo crease_mask=%2)
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\cmask-out.txt" || (copy /y "%M%\cmask-out.txt" "%M%\cmask-fail-%1-%2-%3.txt" >nul& findstr /c:"FAIL" "%M%\cmask-out.txt"& echo FAIL: %1 with crease_mask=%2 %3& set FAIL=1)
findstr /c:", blur weights from a compute pass (32-bit)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the mask not in the config line& set FAIL=1)
findstr /c:"crease mask: mask pass made" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: no mask pass& set FAIL=1)
findstr /r /c:"edge depth: P[0-9]* twin made (depth at set 1,.* mask read, fnv" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the depth twin does not read the mask& set FAIL=1)
findstr /r /c:"; mask passes [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: no mask pass recorded& set FAIL=1)
findstr /r /c:"; flag passes [1-9][0-9]*, skipped (the game's compute state in the command buffer) 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: a flag pass skipped& set FAIL=1)
findstr /r /c:"world copies with depth edges [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: the depth twin was not drawn& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1 %2 %3: see reticulayer.log& set FAIL=1)
echo %1 with crease_mask=%2 %3 done
exit /b 0
rem edge_off_skip: %1 mode. In one run: a copy, the override off (the test switch: what Ctrl+F11 does), a world pass and
rem a world copy, the override on and a world copy before the next world pass (with the key: edge_aa alone), a world
rem pass and the checked world copy. Key off and on: the same pixels with the override off and at the end
:offskip
:offskip
set CS=echo.
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
call :osrun %1 0 plain
call :osrun %1 1 key
fc /b "%M%\os-0.bin" "%M%\os-1.bin" >nul || (echo FAIL: %1: edge_off_skip=1 changes the pixels after the override is on again& set FAIL=1)
fc /b "%M%\os-0.bin.off" "%M%\os-1.bin.off" >nul || (echo FAIL: %1: edge_off_skip=1 changes the pixels with the override off& set FAIL=1)
fc /b "%M%\os-0.bin" "%M%\os-0.bin.off" >nul && (echo FAIL: %1: the override off and on give the same pixels, the A/B proves less& set FAIL=1)
echo %1: edge_off_skip done
exit /b 0
rem one run: %2 the key, %3 OVTEST_OFF
:osrun
:osrun
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
if exist "%M%\os-%2.bin" del "%M%\os-%2.bin"
if exist "%M%\os-%2.bin.off" del "%M%\os-%2.bin.off"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_aa_energy=1& echo edge_depth=1& echo edge_crease=1 0& echo world_any_size=1& %CS%& echo crease_flags=1& echo edge_aa_prepass=1& echo crease_mask=2& echo edge_defer_copy=1& echo pass_tiles=1& echo edge_off_skip=%2)
set OVTEST_DUMP=%M%\os-%2.bin
set OVTEST_OFF=%3
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\offskip-out.txt" || (copy /y "%M%\offskip-out.txt" "%M%\offskip-fail-%1-%2.txt" >nul& findstr /c:"FAIL" "%M%\offskip-out.txt"& echo FAIL: %1 edge_off_skip=%2& set FAIL=1)
set OVTEST_DUMP=
set OVTEST_OFF=
findstr /c:"override on again, before a world pass" "%M%\offskip-out.txt" >nul || (echo FAIL: %1 %2: the override was not switched& set FAIL=1)
if not exist "%M%\os-%2.bin.off" (echo FAIL: %1 %2: no pixels written with the override off& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1 %2: see reticulayer.log& set FAIL=1)
if %2==0 findstr /c:"; depth copies 3;" "%M%\reticulayer\reticulayer_summary.txt" >nul || if %2==0 (echo FAIL: %1: without the key not 3 depth copies, the A/B proves less& set FAIL=1)
if %2==0 findstr /c:"edge_off_skip" "%M%\reticulayer\reticulayer_summary.txt" >nul && (echo FAIL: %1: edge_off_skip counted without the key& set FAIL=1)
if %2==1 findstr /c:"; depth copies 2;" "%M%\reticulayer\reticulayer_summary.txt" >nul || if %2==1 (echo FAIL: %1: with the key not 2 depth copies& set FAIL=1)
if %2==1 findstr /c:"override was off 1" "%M%\reticulayer\reticulayer_summary.txt" >nul || if %2==1 (echo FAIL: %1: the world pass left out not counted& set FAIL=1)
if %2==1 findstr /c:", the depth copy and its passes left out while the override is off" "%M%\reticulayer\reticulayer.log" >nul || if %2==1 (echo FAIL: %1: the key not in the config line& set FAIL=1)
exit /b 0
rem pass_tiles: %1 mode, %2 edge_aa_prepass, %3 plain / energy / defer (edge_defer_copy=1). Key off and on must give the
rem same bytes; edge_aa 0.5 and edge_depth 0.5 must give others (the passes' outputs move pixels here: the A/B is not empty)
:ptile
:ptile
set CI=echo edge_crease=1 0
if %1==edgedepth set CI=echo edge_crease=0
set CS=echo.
if %1==edgeseam set CS=echo seam_blend=22 26 27 28
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
set CE=echo edge_aa_energy=0
if %3==energy set CE=echo edge_aa_energy=1
set CD=echo edge_defer_copy=0
if %3==defer set CD=echo edge_defer_copy=1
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
:ptrun
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
if exist "%M%\pt-%4-%5-%6.bin" del "%M%\pt-%4-%5-%6.bin"
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=%5& %CE%& echo edge_depth=%6& %CI%& echo world_any_size=1& %CS%& echo crease_flags=1& echo edge_aa_prepass=%2& echo crease_mask=2& %CD%& echo pass_tiles=%4)
set OVTEST_DUMP=%M%\pt-%4-%5-%6.bin
set PTR=0
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\ptile-out.txt" || set PTR=1
set OVTEST_DUMP=
if not exist "%M%\pt-%4-%5-%6.bin" (echo FAIL: %1 %2 %3: no pixels written with pass_tiles=%4 edge_aa=%5 edge_depth=%6& set FAIL=1& exit /b 0)
if not %5%6==11 exit /b 0
if %PTR%==1 (copy /y "%M%\ptile-out.txt" "%M%\ptile-fail-%1-%2-%3-%4.txt" >nul& findstr /c:"FAIL" "%M%\ptile-out.txt"& echo FAIL: %1 with edge_aa_prepass=%2 %3 pass_tiles=%4& set FAIL=1)
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1 %2 %3 %4: see reticulayer.log& set FAIL=1)
findstr /r /c:"world copies with depth edges [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3 %4: the depth twin was not drawn& set FAIL=1)
findstr /r /c:"; mask passes [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3 %4: no mask pass recorded& set FAIL=1)
findstr /r /c:"; products passes [1-9][0-9]*, skipped 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3 %4: no products pass recorded& set FAIL=1)
if not %4==1 exit /b 0
findstr /c:", the flag and mask passes reading through group tiles" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the tiles not in the config line& set FAIL=1)
findstr /c:"crease flags: flag pass made (group tiles)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: no tiled flag pass& set FAIL=1)
findstr /c:"edge AA pre-pass: products pass made (group tiles)" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: %1 %2 %3: the products pass tiled, it should keep its fetches& set FAIL=1)
findstr /c:"crease mask: mask pass made (group tiles)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: no tiled mask pass& set FAIL=1)
exit /b 0
rem edge_defer_copy: %1 mode, %2 the extra pass (0 none, 1 empty, 2 a depth clear, 3 the colour copied in first, 4 a draw without depth writes, 5 a draw that can write depth, 6 none but the depth's layout moved, 7 empty on another framebuffer with the same attachments), %3 the key
:skipe
:skipe
if exist "%M%\reticulayer\reticulayer.log" del "%M%\reticulayer\reticulayer.log"
if exist "%M%\reticulayer\reticulayer_summary.txt" del "%M%\reticulayer\reticulayer_summary.txt"
set CS=echo.
if %1==edgehole set CS=echo seam_blend=22 26 27 28^& echo hole_fill=22 26 27 28
> "%M%\reticulayer.ini" (echo [test]& echo defaults=0& echo enabled=1& echo edge_aa=1& echo edge_depth=1& echo edge_crease=1 0& echo world_any_size=1& %CS%& echo crease_flags=1& echo edge_aa_prepass=1& echo crease_mask=2& echo edge_defer_copy=%3)
set OVTEST_EXTRA_PASS=%2
out\ovtest.exe "%M%" %SPV% %1 %GAME% > "%M%\skipe-out.txt" || (copy /y "%M%\skipe-out.txt" "%M%\skipe-fail-%1-%2-%3.txt" >nul& findstr /c:"FAIL" "%M%\skipe-out.txt"& echo FAIL: %1 extra pass %2 edge_defer_copy=%3& set FAIL=1)
set OVTEST_EXTRA_PASS=
findstr /c:"FAILED" "%M%\reticulayer\reticulayer.log" && (echo FAIL: %1 %2 %3: see reticulayer.log& set FAIL=1)
findstr /r /c:"world copies with depth edges [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: the depth twin was not drawn& set FAIL=1)
if %3==0 goto skipeoff
findstr /c:", the depth copy recorded late (dropped when the world pass repeats)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the key not in the config line& set FAIL=1)
set NC=1
if %2==7 set NC=2
findstr /c:"; depth copies %NC%;" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: not %NC% depth copies& set FAIL=1)
findstr /r /c:"; copies recorded late [1-9][0-9]*, dropped (the same world pass again) [0-9]*, world copies while a copy waited 0" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: no copy recorded late, or a world copy while one waited& set FAIL=1)
set SOLO=0
if %2==0 set SOLO=1
if %2==6 set SOLO=1
if %2==7 set SOLO=1
if %2==7 findstr /c:"edge_defer_copy: depth copy and its passes recorded before a pass that attaches the world images or a depth" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: not recorded before the pass on the other framebuffer& set FAIL=1)
if %SOLO%==1 findstr /c:"dropped (the same world pass again) 0," "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: a copy dropped without a second pass& set FAIL=1)
if %SOLO%==1 findstr /c:"edge_defer_copy: depth copy and its passes recorded before the end of the command buffer" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: not recorded at the end of the command buffer& set FAIL=1)
if %2==6 findstr /c:"edge_defer_copy: a layout change waited for (layout 3 -> 4)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the depth's layout change not waited for& set FAIL=1)
if %SOLO%==0 findstr /r /c:"dropped (the same world pass again) [1-9]" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: no copy dropped& set FAIL=1)
if %SOLO%==0 findstr /c:"edge_defer_copy: a waiting depth copy dropped: the same world pass again" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: no log line for the drop& set FAIL=1)
if %2==3 findstr /c:"edge_defer_copy: a layout change waited for (layout" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: %1 %2 %3: the colour copy's barrier not waited for& set FAIL=1)
findstr /c:"; products passes %NC%," "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: not %NC% products passes& set FAIL=1)
echo %1 extra pass %2 edge_defer_copy=%3 done
exit /b 0
:skipeoff
:skipeoff
findstr /c:"copies recorded late" "%M%\reticulayer\reticulayer_summary.txt" >nul && (echo FAIL: %1 %2 %3: copies recorded late with the key off& set FAIL=1)
if %2==1 findstr /c:"; depth copies 2;" "%M%\reticulayer\reticulayer_summary.txt" >nul || (echo FAIL: %1 %2 %3: not two depth copies with the key off& set FAIL=1)
echo %1 extra pass %2 edge_defer_copy=%3 done
exit /b 0
:done
:done
if %FAIL%==1 (echo TESTS FAILED& exit /b 1)
echo ALL TESTS PASSED
exit /b 0

rem The override line of a run with the built-in defaults (split: findstr strings must stay short).
:defaults
:defaults
set D=0
findstr /c:"crt:" /c:"; CRT" "%M%\reticulayer\reticulayer.log" >nul && (echo FAIL: built-in defaults: CRT on without crt=& set D=1)
findstr /c:"filter override: ON, targets: smooth #21 set 0 binding 0, smooth #22 set 0 binding 0, smooth #23 set 0 binding 0," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 1 of 7 missing& set D=1)
findstr /c:" smooth #26 set 0 binding 0, smooth #27 set 0 binding 0, smooth #28 set 0 binding 0, smooth #31 set 0 binding 0;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 2 of 7 missing& set D=1)
findstr /c:"; outline #21 #22 #23 #26 #27 #28 #31; soft edges #22" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 3 of 7 missing& set D=1)
findstr /c:" soft edges #22 (depth bias 4 px + 0.002); end bias #22 (0 px + 2e-05 at the near end);" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 4 of 7 missing& set D=1)
findstr /c:" FSR 1 #21 #22 #23 #26 #27 #28 #31 (sprite sharpen 0.25) (wall gauss 0.7); EASU coherence #26 #27 #28 #31;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 5 of 7 missing& set D=1)
findstr /c:"; EASU alpha #23; corner alpha #26 #27 #28; seam marks #21 #22 #26 #27 #28; hole marks #26 #27 #28; upscale (FSR 1 where magnified) #15 (from 1.25x," "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 6a missing& set D=1)
findstr /c:" #15 (from 1.25x, sharpen 1, soft 0.3, branch, portraits sharpen 0 soft 0.4 on 180x135);" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 6c missing& set D=1)
findstr /c:"(gate 0.15), Simoleon from the embedded font's U+E000; panel scale" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, the Simoleon missing& set D=1)
findstr /c:" on 180x135); edge AA 1 along straight edges (coherence 0.6-0.8 energy-weighted, energy 0.0003-0.001) on the world copy (not the UI)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 6e missing& set D=1)
findstr /c:", and creases 1 (angle 0.17), depth flags from a compute pass, edge AA products from a compute pass (16-bit), blur weights from a compute pass (32-bit), the flag and mask passes reading through group tiles, the depth copy recorded late" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 7 of 8 missing& set D=1)
findstr /c:", the depth copy recorded late (dropped when the world pass repeats), the depth copy and its passes left out while the override is off, and seams blended where two marked piece ends meet, and enclosed 1-2 pixel holes filled;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 7a missing& set D=1)
findstr /c:"holes filled; text redraw: Comic Sans MS at the UI scale (1.25-8x, measured per draw)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 7b missing& set D=1)
findstr /c:"edge_skip_1x: the world edge filters are skipped where the game draws at 1x" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, edge_skip_1x missing& set D=1)
findstr /c:"sprite cache: #26 copies per texture (16-bit colour)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, sprite_cache missing& set D=1)
findstr /c:"U+E000; panel scale: small UI targets rendered at the UI scale (reticulayer.ini, Ctrl+F11 toggles)" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: built-in defaults, part 8 of 8 missing& set D=1)
findstr /c:"upscale: #15 from 1.25x: premultiplied created" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no upscale twin& set D=1)
findstr /c:"world: #15 patched, module created (edge AA 1, energy-weighted;" "%M%\reticulayer\reticulayer.log" >nul || (echo FAIL: no world edge AA module& set D=1)
exit /b %D%
