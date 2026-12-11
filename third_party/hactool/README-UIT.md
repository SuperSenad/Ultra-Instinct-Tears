# hactool in Ultra Instinct Tears

What this folder is: SciresM/hactool at commit 1d64a83450e025622f3468c28fc4164dad2c5ef6 (ISC, `LICENSE`) with its bundled
mbed TLS 2.6.1 (Apache-2.0, `mbedtls/LICENSE`), cJSON (MIT), LZ4 (BSD 2-Clause) and ConvertUTF (Unicode, Inc. notice).
`tools/game_package.py` runs it to merge the player's 1.4.3 update into their own base game and to write the game's
files out; `tools/build_hactool.py` builds it with the build's clang, on the player's PC, when it is first needed.

Changes to upstream, all applied here already:

- the three patches in `tools/hactool/` (taken from totk-pc-recomp, MIT, Copyright (c) 2026 Valiantsin Dzerakh, who took
  `portable.patch` from MacNativeGames' `build_hactool()`, MIT, Copyright (c) 2026 MacNativeGames contributors):
  `portable.patch` (the `MNG_TITLE_KEYS` variable and two relaxed BKTR layout checks in `nca.c`), `unicode.patch`
  (a manifest that makes UTF-8 the process code page; adds `hactool.rc` and `hactool.manifest`) and
  `mbedtls-asm-clobbers.patch` (the clobbers the multiply asm of mbed TLS 2.6.1 lacks);
- `compat/strings.h`: ours, maps `strcasecmp` to the UCRT's `_stricmp` (the builder's trimmed sysroot has no `strings.h`);
- left out: the parts of mbed TLS that hactool does not link (the build uses the 20 modules listed in
  `tools/build_hactool.py` MBEDTLS_C), mbed TLS's tests, programs and build files, and hactool's Makefile.

Licenses together: `third_party/licenses/hactool.txt`. No GPL code is in this folder.
