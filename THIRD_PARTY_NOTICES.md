# Third-party notices

Some parts of Reticulayer were made by others. This page lists them, with the terms that apply to each. Everything
else in Reticulayer is under the MIT License (see `LICENSE`).

## AMD FidelityFX Super Resolution 1 (FSR 1)

Reticulayer uses AMD's method for making pictures bigger without making them blurry. The code for this in `spvpatch.h`,
`catalog.h` and the test program `ovtest.cpp` is based on AMD's file `ffx_fsr1.h`
(https://github.com/GPUOpen-Effects/FidelityFX-FSR), which has this licence:

```
Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files(the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and / or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions :
The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

## Vulkan headers

Vulkan is the technology the game uses to talk to the graphics card. Its header files are needed to build Reticulayer.
They come unchanged from the Khronos Group (https://github.com/KhronosGroup/Vulkan-Headers) and are linked into
`vendor/vulkan-headers` as a git submodule: Copyright 2014-2026 The Khronos Group Inc.; one of the files
(`vk_layer.h`) also Copyright 2015-2023 Valve Corporation and LunarG, Inc. The files used here are under the Apache
License 2.0 or the MIT License, whichever you prefer (SPDX-License-Identifier: Apache-2.0 OR MIT). The full texts
are in `vendor/vulkan-headers/LICENSES/`.

## Vulkan loader

This file is only used on Linux. `vendor/vulkan-loader/vulkan-1.dll` is the 32-bit Windows version of the Khronos
Vulkan loader ("Vulkan Runtime" 1.3.250.0, Copyright (C) 2015-2023, https://github.com/KhronosGroup/Vulkan-Loader). It
is unchanged: the same signed file that graphics card drivers install on Windows. Its licence is the Apache License 2.0;
the full text is in `vendor/vulkan-loader/LICENSE.txt`. Both are included in `reticulayer-wine-addon.dll`.

## Comic Relief

`fonts/ComicRelief-Regular.ttf` is the font Comic Relief 1.200, Copyright 2013 The Comic Relief Project Authors
(https://github.com/loudifier/Comic-Relief), unchanged, as published by Google Fonts. It is included in
`reticulayer.dll`. Its licence is the SIL Open Font License 1.1; the full text is in `fonts/OFL.txt`.

## The Sims Legacy Collection

Reticulayer contains no files from the game. The screenshots in `docs/screenshots` show the game's artwork, which
belongs to its owner and is not under the MIT License. The tests need some parts of the game; they take them from the
copy of the game on your own computer. The redrawn buttons, symbols and mouse pointers follow the look of the game's own
pictures. The MIT License covers only the work done for Reticulayer. It gives you no rights to the game, its artwork or
its trademarks. Reticulayer is an unofficial fan project. The Sims is a trademark of its owner.
