# Third-party notices

Reticulayer has no licence of its own yet. The parts below come from others and stay under their own terms.

## AMD FidelityFX Super Resolution 1 (FSR 1)

The edge-adaptive upscaler (EASU) in `spvpatch.h` is re-written as SPIR-V from `ffx_fsr1.h`
(https://github.com/GPUOpen-Effects/FidelityFX-FSR), under this licence:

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

`include/vulkan/` holds the Khronos Vulkan headers, Copyright 2015-2022 The Khronos Group Inc., licensed under the
Apache License 2.0 (SPDX-License-Identifier: Apache-2.0; the text is in `include/vulkan/LICENSE.txt`), unchanged.

## Vulkan loader

`vendor/vulkan-loader/vulkan-1.dll` is the Khronos Vulkan loader for 32-bit Windows (Vulkan-Loader, "Vulkan Runtime"
1.3.250.0, Copyright (C) 2015-2023, https://github.com/KhronosGroup/Vulkan-Loader), unchanged: the signed build the GPU
driver installs into `C:\Windows\SysWOW64`. Licensed under the Apache License 2.0 (the text is in
`vendor/vulkan-loader/LICENSE.txt`). The build carries both inside `reticulayer-wine.dll`. Only used under Wine /
Proton.

## Comic Sans MS

`fonts/comic.ttf` is Comic Sans MS, Copyright Microsoft Corporation, with one added glyph (the Simoleon at U+E000).
It is not covered by this project; Microsoft's terms for the font apply.

## The Sims Legacy Collection

The game's shaders are not in this repository: `test.bat` extracts them from the user's own `Sims.exe`
(`ovtest extract`). The Sims is a trademark of its owner; this is an unofficial fan project.
