# AMD FidelityFX SDK 1.1.4 (subset): the FSR 3.1 upscaler

From <https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/tree/v1.1.4> (Copyright (C) 2024 Advanced Micro
Devices, Inc., MIT, `LICENSE.txt`), as prepared by Savage Wind (<https://github.com/Revivedx/SavageWindRecomp> @ bf6146c,
MIT, `../licenses/SavageWindRecomp.txt`) and totk-pc-recomp (<https://github.com/valentderah/totk-pc-recomp> @ 889da4e,
MIT, `../licenses/valentderah-totk-recomp.txt`). `src/vk/vk_fsr3.cpp` drives the upscaler on the SDK's Vulkan backend
directly, without AMD's ffx-api DLLs: nothing is downloaded or shipped at run time.

What is here:

- `sdk/include/FidelityFX/host` and `gpu`: the SDK's public and shader headers (the other effects' headers stay,
  unchanged, because the SDK's own headers include each other).
- `sdk/src/components/fsr3upscaler`, `sdk/src/backends/vk/ffx_vk.cpp` with its `shaders/fsr3upscaler` (GLSL),
  `sdk/src/shared`, `sdk/src/backends/shared/ffx_shader_blobs.h`.
- `spirv/ffx_fsr3upscaler_vk.h`: the upscaler's passes compiled to SPIR-V with their bindings (one permutation per
  pass: HDR input, render-size motion vectors without jitter, depth not inverted; 32-bit and 16-bit floats; this game
  uses the 32-bit ones). AMD's shaders, no game data.
- `ffx_compat.h` (Savage Wind): force-included into the SDK's sources so they build with clang.
- `stdshim/` (this project): the few C++ standard library pieces the SDK uses (a mutex, a shared mutex, a lock guard,
  popcount, a debug-name conversion), because the game's builder ships a reduced libc++.

Changes to AMD's files are marked in them: Savage Wind's (64-byte aligned backend scratch arrays, doubled context size
where `wchar_t` is 4 bytes, all six descriptor pool sizes, a Catmull-Rom history reprojection) and totk-pc-recomp's
(the luma history declared `rgba16f`, the backend's memory type choice skipping protected and AMD device-coherent types).
