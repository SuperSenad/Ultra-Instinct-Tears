"""Write build/build.ninja for the runtime + the generated game code, and run ninja (MSYS2 CLANG64 clang/ninja).

usage: python tools/build_game.py [--generated data/generated] [--target probe_cpu] [-j N] [--cpus N] [--no-dlss]
                                 [--opt O2|O3] [--lto off|thin] [--pgo off|gen|use] [--profile build/pgo/uit.profdata]
--opt, --lto, --pgo (tools/setup.py --O3, --lto, --pgo-profile / --pgo): compiler options for speed, everything else
the same. --pgo gen builds the profiling exe (counters in build/pgo/*.profraw, src/host/pgo.c), --pgo use builds with
the merged profile (llvm-profdata merge, which setup.py runs).
Every object is compiled first, then the exe is linked. A failed ThinLTO link is tried once more with a quarter of the
link jobs; if it fails again the exit code is 3 (tools/setup.py then builds again with the normal link).
The ultratears target links UltraInstinctTears.exe in the game folder itself (its debug symbols:
build/UltraInstinctTears.pdb).
Run in the game folder (tools/setup.py does): the generated C is in data/ (derived from the game), objects and
executables go to build/; neither is ever in git.
"""
import argparse
import os
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
from toolchain import CLANG64, env as tool_env  # noqa: E402
import version  # noqa: E402
import fsutil  # noqa: E402   [UIT 0496]

RUNTIME = ['src/runtime/dispatch.c', 'src/runtime/loader.c', 'src/runtime/platform/windows.c']
TARGETS = {'probe_cpu': ['src/probe/probe_cpu.c'],
           'ultratears': ['src/host/boot.c', 'src/host/guest.c', 'src/host/svc.c', 'src/host/threads.c', 'src/host/preempt_win.c', 'src/host/ipc.c',
                    'src/host/services_lm.c', 'src/host/overrides_oe.c',
                    'src/host/overrides_time.c',
                    'src/host/fs.c', 'src/host/modfs.c', 'src/host/restbl.c', 'src/host/uit_display.c', 'src/host/uit_lift.c', 'src/host/uit_playtime.c', 'src/host/uit_fov.c', 'src/host/uit_photo.c', 'src/host/romfix.c', 'src/host/prompts.c', 'src/host/prompt_live.c', 'src/host/zstd_native.c', 'src/host/native_libc.c', 'src/host/rowcache.c', 'src/host/save_txn.c', 'src/host/account.c',
                    'src/host/overrides_applet.c', 'src/host/overrides_input.c',
                    'src/host/audio_renderer.c', 'src/host/audio_mixer.c', 'src/host/audio_effects.c',
                    'src/host/audio_reverb.c', 'src/host/opus_codec.c', 'src/host/movie_host.c', 'src/host/hid_feedback.c',
                    'src/host/shared_font.c',
                    'src/host/window_sdl.c', 'src/vk/vk.c', 'src/vk/present.c', 'src/vk/present_fsr.c', 'src/vk/present_color.c', 'src/vk/present_hdr.c', 'src/vk/latency.c', 'src/vk/dlss.c', 'src/host/motion_fusion.c', 'src/host/mouse_direct.c',
                    'src/host/profiler.c', 'src/host/nv_profile.c', 'src/host/watch.c', 'src/host/fps_unlock.c', 'src/host/pgo.c',
                    'src/host/uit_overlay.c', 'src/host/overlay_live.c', 'src/vk/overlay_vk.c',
                    'src/host/uit_bench.c', 'src/host/bench_live.c',   # [UIT 0302] the benchmark
                    'src/host/screenshot.c',   # [UIT 0346] screenshots
                    'src/host/input_bind.c',
                    'src/host/amiibo.c', 'src/host/nfp.c', 'src/host/cheats.c',
                    'src/host/swkbd.c', 'src/host/swkbd_host.c']}   # [UIT 0171/0172] the in-game overlay; [UIT 0174] its Controls tab; [UIT 0175] amiibo from files, cheats; [UIT 0177] the software keyboard
# The graphics front end (MacNativeGames' NVN layer) with its macOS stand-ins: own include paths, own rule
GFX = ['src/gfx/nvn/hle_nvn.c', 'src/gfx/nvn/nvn_tex.c', 'src/gfx/nvn/totk_nvn_ext.c', 'src/gfx/nvn/nvn_registry.c',
       'src/gfx/nvn/nvn_thunks.gen.c', 'src/gfx/nvn/nvn_dirty_win.c', 'src/gfx/nvn/totk_timeline_win.c',
       'src/gfx/nvn/nvn_names.gen.c', 'src/gfx/backend_null.c', 'src/gfx/gfx_bridge.c',
       'src/gfx/front_win.c', 'src/gfx/nvn/totk_vpool_win.c', 'src/gfx/backend_vk.c', 'src/gfx/vkb_tex.c', 'src/gfx/vkb_shader.c', 'src/gfx/vkb_spv.c', 'src/gfx/vkb_audit.c', 'src/gfx/vkb_copy.c', 'src/gfx/vkb_desc.c', 'src/gfx/vkb_shadow.c', 'src/gfx/vkb_ucap.c', 'src/gfx/vkb_gpuw.c', 'src/gfx/uit_prof.c', 'src/gfx/uit_frametime.c',
       'src/gfx/vkb_draw.c', 'src/gfx/tex/nvn_deswizzle.c', 'src/gfx/tex/astc.c', 'src/gfx/vkb_bc7.c',
       'src/gfx/tex/bc7.cpp', 'src/gfx/tex/bc7enc/bc7enc.cpp', 'src/gfx/tex/bc7enc/rgbcx.cpp', 'src/gfx/tex/bc7key.c',
       'src/gfx/vkb_dlss.c', 'src/gfx/uit_camjit.c', 'src/gfx/vkb_hdr.c', 'src/gfx/vkb_hdr_spv.c', 'src/gfx/vkb_fogprobe.c', 'src/vk/dlss_sl.c',
       'src/vk/vk_fg.cpp',   # [UIT 0574] AMD FSR 3 frame generation
       'third_party/FidelityFX/sdk/src/components/frameinterpolation/ffx_frameinterpolation.cpp', 'third_party/FidelityFX/sdk/src/components/opticalflow/ffx_opticalflow.cpp',
       'src/vk/vk_fsr3.cpp',   # [UIT 0487] AMD FSR 3.1, and below the FidelityFX SDK 1.1.4 subset it drives (MIT)
       'third_party/FidelityFX/sdk/src/backends/vk/ffx_vk.cpp', 'third_party/FidelityFX/sdk/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp',
       'third_party/FidelityFX/sdk/src/shared/ffx_assert.cpp', 'third_party/FidelityFX/sdk/src/shared/ffx_object_management.cpp',
       'third_party/FidelityFX/sdk/src/shared/ffx_breadcrumbs_list.cpp', 'third_party/FidelityFX/sdk/src/shared/ffx_message.cpp',
       'src/gfx/vkb_mem.c', 'src/gfx/vkb_pfor.c']   # [UIT 0075] texture memory ([UIT 0104] our own suballocator, src/gfx/vkb_suballoc.h)
GFX_INCLUDES = '-Isrc/gfx -Isrc/gfx/nvn -Isrc/gfx/nvn/include -Isrc/gfx/compat'
# [UIT 0235] the graphics code compiles without warnings (-Wno-everything, was -w), except the few that are always a bug:
# a function that calls itself on every path (0232's img_unlock did: black screen at boot) stops the build. (-w would
# silence these errors too.)
GFX_WARN = '-Wno-everything -Werror=infinite-recursion'


LIBS = '-static -Wl,--error-limit=0 -Wl,--disable-high-entropy-va -pthread -ldbghelp -lwinmm -lsynchronization -lshell32 -lopus -lvpx -lzstd -lSDL3 -liconv' \
       ' -luser32 -lgdi32 -limm32 -lole32 -loleaut32 -lversion -luuid -ladvapi32 -lsetupapi -ldinput8 -lbcrypt -lc++'
# [UIT 0121] every thread's default stack: 64 MiB reserved, committed only as it is used (the PE header's stack reserve;
# the commit stays the default page). The game's threads take this default (src/runtime/platform/windows.c
# plat_guest_stack_size reads it back and = PLAT_GUEST_STACK): room for any -O0 frame, with a guard page so an overflow
# is reported as one.
LIBS += ' -Wl,--stack,67108864'
# [UIT 0259] UltraInstinctTears.exe is linked for the Windows GUI subsystem: started without standard handles (the
# launcher's Play before 0259, a double-click) a console program gets a console window from Windows, and every line the
# game logged went to it one character at a time, stalling the threads that log (Play with log, which gives it a file,
# ran smoother). main() still runs: MinGW's WinMainCRTStartup calls it with argc / argv. The helper programs built by
# --target (probes, tests) stay console programs: their output is read from the console.
GUI_SUBSYSTEM = '-Wl,--subsystem,windows'
# Host/runtime keeps full CodeView types. Generated game C is line tables only: those
# files are huge, and a full type stream makes the PDB (and the mostly serial type-merge
# at the link) very large. -gcodeview-ghash writes .debug$H so the link can use GHASH.
HOST_DEBUG = '-g -gcodeview -gcodeview-ghash'
GAME_DEBUG = '-gline-tables-only -gcodeview -gcodeview-ghash'
CFLAGS = f'-O2 -march=x86-64-v3 {HOST_DEBUG} -fno-strict-aliasing -D_FILE_OFFSET_BITS=64'


def with_game_debug(cflags):
    """Line-table CodeView for generated game C (and the same ghash hashes as the host)."""
    return cflags.replace(HOST_DEBUG, GAME_DEBUG) + ' -w -Isrc/runtime'


GAME_CFLAGS = with_game_debug(CFLAGS)


def speed_flags(a):
    """[UIT 0019] --opt / --lto / --pgo: added to every compile (and the link); the huge -O0 game files stay as they
    are (no LTO, no instrumentation: their -O0 is about compile time, see below)."""
    global CFLAGS, GAME_CFLAGS, GAME_O0_FLAGS, LINK_EXTRA
    GAME_O0_FLAGS = with_game_debug(CFLAGS).replace('-O2', '-O0') + O0_OUTLINE
    extra, link = [], []
    if a.opt == 'O3':
        CFLAGS = CFLAGS.replace('-O2', '-O3')
    if a.lto == 'thin':
        # The Windows build invokes MinGW ld.lld (clang -fuse-ld=lld, -m i386pep), not lld-link.
        # GNU-style flags are the ones that driver accepts; it rewrites them for the COFF linker
        # (--thinlto-jobs=N -> /opt:lldltojobs=N, --thinlto-cache-dir= -> /lldltocache:).
        extra.append('-flto=thin')
        link += ['-flto=thin',
                 '-Wl,--thinlto-cache-dir=build/lto-cache',
                 '-Wl,--thinlto-cache-policy=cache_size_bytes=16g:prune_after=336h:prune_interval=24h',
                 '-Wl,--thinlto-jobs=$ltojobs', f'-O{a.opt[1]}']
    if a.pgo == 'gen':
        extra += ['-fprofile-generate', '-DUIT_PGO_GEN']
        link.append('-fprofile-generate')
    elif a.pgo == 'use':
        prof = (ROOT / a.profile)
        if not prof.is_file():
            sys.exit(f'--pgo use: {a.profile} not found (tools/setup.py --pgo merges build/pgo/*.profraw into it)')
        # a stale or partial profile only loses speed where code changed: no warnings for each such function
        extra += [f'-fprofile-use={pathlib.Path(a.profile).as_posix()}', '-Wno-profile-instr-unprofiled',
                  '-Wno-profile-instr-out-of-date', '-Wno-profile-instr-missing', '-Wno-backend-plugin']
    CFLAGS = ' '.join([CFLAGS] + extra)
    GAME_CFLAGS = with_game_debug(CFLAGS)
    LINK_EXTRA = ' '.join(link)
    if a.opt != 'O2' or a.lto != 'off' or a.pgo != 'off':
        print(f'speed options: {a.opt}, LTO {a.lto}, PGO {a.pgo}' + (f' ({a.profile})' if a.pgo == 'use' else ''), flush=True)


# [UIT 0121] The huge -O0 files (below) call runtime/simd.h's FP / vector helpers instead of expanding them: -O0 gives
# every always_inline expansion its own stack slots and never reuses one, so a function with tens of thousands of FP
# instructions needed an 8.4 MiB frame (the 0x80559cc20 crash: ___chkstk_ms ran off an 8 MiB thread stack). Outlined,
# a lifted stand-in's frame is 13-19x smaller (16K instructions, 30% SIMD: 1,765,544 -> 136,424 bytes) and the file
# compiles 6-7x faster; the helpers are the same code (tools/tests/test_fpcr_host.c built -O2 inline against -O0
# outlined: bit-identical). A define on the command line, not an edit of simd.h: simd.h stays byte-identical, so an
# update recompiles only these files, not every game file. tools/check_frames.py checks the frames after the build.
O0_OUTLINE = ' -Dalways_inline=noinline'
# [UIT 0370] tools/lifter/gen.py TOTK_LIFT_SPLIT_HUGE: the first line of a split function's fast part. Such a file is
# built with the game's flags and optimization through tools/cc_try.py, under SPLIT_SECONDS, else -O0 (still correct:
# the fast part is complete code; only slower). Without -flto=thin: ThinLTO would run the expensive part (code
# generation) at the link, where no time limit can stop one slow file without stopping the whole link. PGO stays.
SPLIT_MARK = '/* [UIT 0370] fast part of a split function: optimized (tools/build_game.py) */'
SPLIT_SECONDS = 900
SPLIT_POOL = 4


def split_rule(a):
    """[UIT 0370] The ninja rule (and its pool) for the fast parts of split functions. [UIT 0371] Each file is one
    region of about gen.py SPLIT_REGION instructions (a few hundred MB at -O2): four at a time."""
    py = pathlib.Path(sys.executable).as_posix()
    opt = GAME_CFLAGS.replace(' -flto=thin', '')
    return (['pool split', f'  depth = {SPLIT_POOL}']
            + ['rule gamesplit',
               f'  command = "{py}" tools/cc_try.py --stamp .split {a.split_sec} $in $out -- '
               f'clang -MD -MF $out.d {opt} -c $in -o $out -- clang -MD -MF $out.d {GAME_O0_FLAGS} -c $in -o $out',
               '  depfile = $out.d',
               '  deps = gcc',
               '  pool = split'])
GAME_O0_FLAGS = GAME_CFLAGS.replace('-O2', '-O0') + O0_OUTLINE
LINK_EXTRA = ''


def rel(p):
    return pathlib.Path(os.path.relpath(p, ROOT)).as_posix()


def write_if_changed(path, text):   # an unchanged file keeps its time: nothing rebuilds
    if not path.is_file() or path.read_text(encoding='utf-8') != text:
        path.write_text(text, encoding='utf-8')


def icon_header(build):
    """build/uit_icon.h: assets/uit-256.png as bytes, so the window gets its icon at run time (SDL_LoadPNG_IO) even
    when the exe was linked without the resource (no resource compiler)."""
    data = (ROOT / 'assets/uit-256.png').read_bytes()
    rows = [','.join(str(b) for b in data[i:i + 32]) for i in range(0, len(data), 32)]
    write_if_changed(build / 'uit_icon.h', '// generated by tools/build_game.py from assets/uit-256.png: do not edit\n'
                     f'static const unsigned char kUitIconPng[] = {{\n' + ',\n'.join(rows) + '};\n')


def font_header(build):
    """[UIT 0171] build/uit_font.h: the launcher's fonts (third_party/inter, SIL OFL 1.1) as bytes for the in-game
    overlay's font atlas (src/host/uit_overlay.c, built the first time the overlay is shown)."""
    out = ['// generated by tools/build_game.py from third_party/inter: do not edit\n']
    for name, f in (('kInterRegular', 'Inter-Regular.ttf'), ('kInterSemiBold', 'Inter-SemiBold.ttf')):
        data = (ROOT / 'third_party/inter' / f).read_bytes()
        rows = [','.join(str(b) for b in data[i:i + 32]) for i in range(0, len(data), 32)]
        out.append(f'static const unsigned char {name}[] = {{\n' + ',\n'.join(rows) + '};\n')
    write_if_changed(build / 'uit_font.h', ''.join(out))


def version_files(build):
    """build/version.h (the version and commit, tools/version.py) and the exe's resources: icon and version info."""
    v, commit = version.current()
    n = ','.join(str(x) for x in version.numbers(v))
    write_if_changed(build / 'version.h', f'#define ULTRS_VERSION "{v}"\n#define ULTRS_COMMIT "{commit}"\n')
    try:   # [UIT 0511] the defaults the settings file does not hold (src/host/boot.c)
        import uit_defaults
        text = uit_defaults.header(uit_defaults.implied(), uit_defaults.fixed().keys())   # [UIT 0513] and the fixed ones
    except (ImportError, OSError) as e:
        print(f'warning: launcher/settings.ini defaults not read ({e}): the game gets none', flush=True)
        text = ('static const char *const uit_default_env[][2] = {\n    {0, 0}\n};\n'
                'static const char *const uit_fixed_keys[] = {\n    0\n};\n')
    write_if_changed(build / 'uit_defaults.h', text)
    write_if_changed(build / 'uit.rc', f'''1 ICON "assets/uit.ico"
1 VERSIONINFO
FILEVERSION {n}
PRODUCTVERSION {n}
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "Ultra Instinct Tears contributors (based on UltraTears by kuraeow)"
      VALUE "FileDescription", "Ultra Instinct Tears"
      VALUE "FileVersion", "{v} ({commit})"
      VALUE "LegalCopyright", "GPL-3.0-or-later. Not affiliated with Nintendo."
      VALUE "OriginalFilename", "UltraInstinctTears.exe"
      VALUE "ProductName", "Ultra Instinct Tears"
      VALUE "ProductVersion", "{v}"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
''')
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--generated', default='data/generated')
    ap.add_argument('--target', default='probe_cpu')
    ap.add_argument('-j', type=int, default=0, help='parallel jobs (default: --cpus)')
    ap.add_argument('--cpus', type=int, default=8, help='logical CPUs the build may use (affinity); the rest stay free for the user')
    ap.add_argument('--no-dlss', action='store_true', help='build src/vk/dlss_sl.c as stubs (TOTK_UPSCALER=dlss then runs FSR)')
    ap.add_argument('--opt', choices=('O2', 'O3'), default='O2', help='optimization level (default O2)')
    ap.add_argument('--lto', choices=('off', 'thin'), default='off', help='ThinLTO: inlining across files at the link')
    ap.add_argument('--pgo', choices=('off', 'gen', 'use'), default='off',
                    help='profile-guided optimization: gen = the profiling build, use = optimize with --profile')
    ap.add_argument('--profile', default='build/pgo/uit.profdata', help='the merged profile for --pgo use')
    ap.add_argument('--o0-try', type=int, default=0, metavar='SECONDS',
                    help='[UIT 0359] build the files that would be -O0 at -O1 first, up to SECONDS each (0: off)')
    ap.add_argument('--split-sec', type=int, default=SPLIT_SECONDS, metavar='SECONDS',
                    help='[UIT 0370] time limit for the optimized build of a split function\'s fast part (then -O0)')
    a = ap.parse_args()
    speed_flags(a)
    a.j = a.j or a.cpus
    gen = ROOT / a.generated
    build = ROOT / 'build'
    build.mkdir(exist_ok=True)
    if a.lto == 'thin':
        (build / 'lto-cache').mkdir(exist_ok=True)   # under build/: the updater never replaces this folder
    lines = [
        'builddir = build',   # ninja's own state (.ninja_log, .ninja_deps) in build/, not beside the sources
        f'cflags = {CFLAGS} -Wall -Wno-unused-function -Werror=infinite-recursion -Ibuild',   # build/version.h (the game's code: not, so a new version rebuilds nothing of it)
        f'gameflags = {GAME_CFLAGS}',
        'rule cc',
        '  command = clang -MD -MF $out.d $cflags -c $in -o $out',
        '  depfile = $out.d',
        '  deps = gcc',
        f'gfxflags = {CFLAGS} {GFX_WARN} {GFX_INCLUDES}',
        'rule gfxcc',
        '  command = clang -MD -MF $out.d $gfxflags -c $in -o $out',
        '  depfile = $out.d',
        '  deps = gcc',
        'rule gfxcxx',   # C++ (the BC7 encoder): no exceptions or RTTI, static libc++ at the link
        '  command = clang++ -MD -MF $out.d $gfxflags -std=c++17 -fno-exceptions -fno-rtti -c $in -o $out',
        '  depfile = $out.d',
        '  deps = gcc',
        'rule gamecc',
        '  command = clang -MD -MF $out.d $gameflags -c $in -o $out',   # runtime headers (cpu.h, simd*.h) are inlined
        '  depfile = $out.d',
        '  deps = gcc',
        # [UIT 0359] --o0-try: the files that would be built -O0 are tried at -O1 first, under a time limit, two at a
        # time (an -O1 build of such a file can take gigabytes); tools/cc_try.py falls back to -O0 and remembers it.
        # Only written with --o0-try: off, build.ninja is exactly as before.
        *(['pool o0try',
           '  depth = 2',
           'rule gametry',
           f'  command = "{pathlib.Path(sys.executable).as_posix()}" tools/cc_try.py $trysec $in $out -- '
           'clang -MD -MF $out.d $tryflags -c $in -o $out -- clang -MD -MF $out.d $gameflags -c $in -o $out',
           '  depfile = $out.d',
           '  deps = gcc',
           '  pool = o0try'] if a.o0_try > 0 else []),
        'rule rc',   # ([UIT 0370] the split rule goes in here when a file needs it: split_rule)
        '  command = llvm-windres --target=pe-x86-64 -I . $in -o $out',
        # --threads matches the CPU mask. -Xlink,-debug:ghash is how MinGW ld.lld
        # takes /DEBUG:GHASH (faster PDB type merging); --pdb already turns debug on.
        'rule link',
        f'  command = clang -fuse-ld=lld -g {LINK_EXTRA + " " if LINK_EXTRA else ""}'
        '-Wl,--threads=$ltojobs -Wl,-Xlink,-debug:ghash -Wl,--pdb=$pdb '
        f'-o $out @$out.rsp {LIBS} $subsystem',
        '  rspfile = $out.rsp',
        '  rspfile_content = $in',
        '',
    ]
    objs = []
    for src in RUNTIME + TARGETS[a.target]:
        obj = f'build/obj/{src[:-2].replace("/", "_")}.o'
        lines.append(f'build {obj}: cc {src}')
        objs.append(obj)
    if a.target == 'ultratears':
        # the icon (assets/uit.ico, README.md, Legal) and version in the resources; optional: without a resource
        # compiler the exe links without them and the window still gets its icon at run time (build/uit_icon.h)
        print(f'Ultra Instinct Tears {version_files(build)}', flush=True)
        icon_header(build)
        font_header(build)
        import shutil
        if shutil.which('llvm-windres', path=tool_env().get('PATH')):
            lines.append('build build/obj/uit_res.o: rc build/uit.rc | assets/uit.ico')
            objs.append('build/obj/uit_res.o')
        else:
            print('  note: no llvm-windres found, so the exe is built without its icon resource and version info '
                  '(it works the same; the window still shows the icon)', flush=True)
        for src in GFX:
            cxx = src.endswith('.cpp')
            obj = f'build/obj/{src.rsplit(".", 1)[0].replace("/", "_")}.o'
            lines.append(f'build {obj}: {"gfxcxx" if cxx else "gfxcc"} {src}')
            if src in ('src/vk/vk_fsr3.cpp', 'src/vk/vk_fg.cpp') or src.startswith('third_party/FidelityFX/'):
                # [UIT 0487] the SDK's own include layout; ffx_compat.h force-included so AMD's sources build with clang
                # unchanged; -w: AMD's code is not ours to fix
                ffx = 'third_party/FidelityFX'
                lines.append(f'  gfxflags = {CFLAGS} -w -I{ffx}/stdshim {GFX_INCLUDES} -Isrc/vk -include {ffx}/ffx_compat.h -I{ffx}/sdk/include '
                             f'-I{ffx}/sdk/src/shared -I{ffx}/sdk/src/backends/shared -I{ffx}/spirv -I{ffx}')
            if src == 'src/host/window_sdl.c':
                lines.append(f'  gfxflags = {CFLAGS} {GFX_WARN} {GFX_INCLUDES} -Ibuild')   # build/uit_icon.h
            if src == 'src/vk/dlss_sl.c':
                # plain C on src/vk/sl_abi.h: no Streamline SDK or C++ standard library needed to build; the SDK's DLLs
                # are loaded at run time (tools/setup.py copies them next to the exe)
                if a.no_dlss:
                    print('DLSS: off (--no-dlss): stubs, TOTK_UPSCALER=dlss runs FSR', flush=True)
                    lines.append(f'  gfxflags = {CFLAGS} {GFX_WARN} {GFX_INCLUDES} -DTOTK_NO_DLSS')
                else:
                    print('DLSS: built in (Streamline 2.14.16 ABI; its DLLs are loaded at run time from the exe\'s folder)', flush=True)
            objs.append(obj)
    game_objs, o0_objs, split_objs, game_srcs = [], [], [], []
    rule_at = next(i for i, l in enumerate(lines) if l.startswith('rule rc'))
    for module in ('main', 'subsdk0', 'sdk'):
        for c in sorted((gen / module).glob('*.c')):
            obj = f'build/game/{module}/{c.stem}.o'
            game_srcs.append(rel(c))
            lines.append(f'build {obj}: gamecc {rel(c)}')
            text = c.read_text(errors='replace')
            if SPLIT_MARK in text:   # [UIT 0370] see split_rule
                if not split_objs:
                    lines[rule_at:rule_at] = split_rule(a)
                lines[-1] = f'build {obj}: gamesplit {rel(c)}'
                split_objs.append(obj)
                game_objs.append(obj)
                continue
            pathlib.Path(ROOT / (obj + '.split')).unlink(missing_ok=True)
            # [temporary] a function with an unresolved computed branch is one switch over every
            # instruction; with thousands of labels clang -O1/-O2 takes from minutes to hours per file (main_376:
            # 20+ min at -O1), -O0 15 s. Such functions run unoptimized until their tables resolve. [UIT 0121] With
            # the SIMD helpers called, not expanded (O0_OUTLINE above): -O0 does not reuse stack slots.
            if 'L_dispatch:' in text and text.count(chr(10) + 'L_') > 2000:
                # [UIT 0371] not the complete part of a split function (it declares rt_split_cold): it runs only
                # the rest of a block after a jump the fast part has no label for, so an -O1 try (up to --o0-try
                # seconds each) would only lengthen setup
                if a.o0_try > 0 and 'rt_split_cold(' not in text:   # [UIT 0359]
                    lines[-1] = f'build {obj}: gametry {rel(c)}'
                    lines.append(f'  tryflags = {GAME_O0_FLAGS.replace("-O0", "-O1")}')
                    lines.append(f'  trysec = {a.o0_try}')
                else:
                    pathlib.Path(ROOT / (obj + '.try')).unlink(missing_ok=True)
                lines.append('  gameflags = ' + GAME_O0_FLAGS)
                o0_objs.append(obj)
            game_objs.append(obj)
    if not game_objs:
        sys.exit(f'no generated C in {gen}: run tools/gen_game.py first')
    exe = 'UltraInstinctTears.exe' if a.target == 'ultratears' else f'build/{a.target}.exe'   # the game: in the game folder
    lines.append(f'build {exe}: link {" ".join(objs + game_objs)}')
    lines.append(f'  pdb = build/{pathlib.Path(exe).stem}.pdb')
    if a.target == 'ultratears':   # [UIT 0259] the game: a GUI program, never a console window (GUI_SUBSYSTEM)
        lines.append(f'  subsystem = {GUI_SUBSYSTEM}')
    lines.append(f'  ltojobs = {a.cpus}')   # ThinLTO's parallel jobs at the link (a retry after a failed link uses fewer)
    lines.append(f'build objs: phony {" ".join(objs + game_objs)}')   # [UIT] everything but the link: compiled first
    lines.append(f'default {exe}')
    text = '\n'.join(lines) + '\n'
    write_atomic(build / 'build.ninja', text)   # [UIT 0432] never half a build.ninja after a power cut
    bad_c = damaged_sources(build, [ROOT / src for src in game_srcs])   # [UIT 0432]
    if bad_c:
        print(f'{len(bad_c)} of the translated game files were damaged (for example by a power cut during an '
              f'earlier run), first {bad_c[0].name}. The game code is translated again.', flush=True)
        sys.exit(GEN_DAMAGED)
    remove_leftovers(build)
    retry_busy(split_objs + o0_objs)   # [UIT 0445]
    env = tool_env()
    print(f'{len(game_objs)} generated files, {len(objs)} runtime files', flush=True)
    # The user works on this PC during builds: ninja starts suspended, gets the first --cpus logical CPUs and
    # below-normal priority, then runs; every clang it starts inherits both, so the other CPUs stay free.
    ninja = [str(CLANG64 / 'ninja.exe'), '-C', str(ROOT), '-f', 'build/build.ninja', f'-j{a.j}', '-k', '0']

    def retry_jobs():   # the link command changes (fewer ThinLTO jobs, less memory at once): ninja links again
        write_atomic(build / 'build.ninja', text.replace(f'  ltojobs = {a.cpus}\n', f'  ltojobs = {lto_retry_jobs(a.cpus)}\n'))
    link_objs = objs + game_objs
    import obj_check
    rc = compile_then_link(lambda target: run_limited(ninja + ([target] if target else []), env, (1 << a.cpus) - 1),
                           a.lto == 'thin', retry_jobs,
                           check_objs=lambda keep=False: obj_check.verify(ROOT, build, link_objs, a.cpus, keep),
                           remake=lambda out: remake_for_link(out, gen, link_objs, build),
                           reset_logs=lambda: reset_ninja_logs(build))
    if rc == 0:
        o0_list(build, o0_objs, split_objs)
        frame_report(exe, o0_objs + [o for o in split_objs if o0_level(o, '.split') == 'O0'])
    sys.exit(rc)


def o0_stamp(obj, ext):
    import json
    try:
        return json.loads((ROOT / (obj + ext)).read_text())
    except (OSError, ValueError):
        return {}


def retry_busy(objs):
    """[UIT 0445] A file tools/cc_try.py built -O0 only because the PC was busy (its stamp says "busy") is built again,
    optimized first: its object is removed, so ninja runs the step (an up-to-date object is never built again)."""
    again = []
    for o in objs:
        for ext in ('.split', '.try'):
            st = o0_stamp(o, ext)
            if st.get('busy') and st.get('level') == 'O0':
                (ROOT / o).unlink(missing_ok=True)
                again.append(pathlib.Path(o).stem)
    if again:
        print(f'trying optimized again (built -O0 last time because the PC was busy): {", ".join(again)}', flush=True)


def fallback_why(obj, ext):
    """[UIT 0445] Why cc_try built the file -O0 ('' when it did not say)."""
    st = o0_stamp(obj, ext)
    return ('PC busy, tried again next build' if st.get('busy') else st.get('why', '')) if st.get('level') == 'O0' else ''


def o0_level(obj, ext='.try'):
    """[UIT 0359] How tools/cc_try.py built an -O0 candidate: 'O1', or 'O0' (also when it was not tried).
    [UIT 0370] ext '.split': a split function's fast part, 'O2' or 'O0'."""
    import json
    try:
        ok = json.loads((ROOT / (obj + ext)).read_text()).get('level') == 'opt'
    except (OSError, ValueError):
        ok = False
    return ('O2' if ext == '.split' else 'O1') if ok else 'O0'


def o0_list(build, o0_objs, split_objs=()):
    """[UIT 0359] build/o0-files.txt: each game file that is a candidate for -O0 and how it was built ("main_966 O0"),
    for the CPU profiler's report (src/host/profiler.c), and a line about the ones built optimized. [UIT 0370] The
    fast parts of split functions too ("main_403 O2": the profile then says "-O2, normally -O0")."""
    rows = [(pathlib.Path(o).stem, o0_level(o)) for o in o0_objs]
    srows = [(pathlib.Path(o).stem, o0_level(o, '.split')) for o in split_objs]
    write_if_changed(build / 'o0-files.txt', ''.join(f'{s} {lv}\n' for s, lv in rows + srows))
    opt = [s for s, lv in rows if lv != 'O0']
    if opt:
        print(f'{len(opt)} of {len(rows)} file(s) that are normally -O0 built at -O1: {", ".join(opt)}', flush=True)
    if srows:
        fast = [s for s, lv in srows if lv == 'O2']
        slow = [(s, o) for (s, lv), o in zip(srows, split_objs) if lv != 'O2']
        # [UIT 0445] each one with its reason (a line the problem report's rebuild/update log carries)
        print(f'split functions (TOTK_LIFT_SPLIT_HUGE): {len(fast)} of {len(srows)} fast part(s) built optimized'
              + ('; WARNING, built -O0 instead: ' + ', '.join(f'{s} ({fallback_why(o, ".split") or "not tried"})' for s, o in slow)
                 if slow else ''), flush=True)


FRAME_WARN = 4 << 20   # [UIT 0121] the game's threads have 64 MiB stacks; a frame above this is reported


def frame_report(exe, o0_objs):
    """[UIT 0121] The largest stack frames after a build (tools/check_frames.py): the -O0 game files by name, everything
    else in the exe. A warning only, the build stands: the threads' 64 MiB stacks hold far more than FRAME_WARN."""
    try:
        import check_frames
        over, allf, _ = check_frames.check([ROOT / o for o in o0_objs] + [ROOT / exe], FRAME_WARN)
        if allf:
            b, n, f = allf[0]
            n0 = sum(o0_level(o) == 'O0' for o in o0_objs)
            print(f'stack frames: the largest is {b:,} bytes ({n}, {pathlib.Path(f).name}); {n0} file(s) '
                  f'built at -O0', flush=True)
        for b, n, f in over[:10]:
            print(f'  WARNING: {n} ({pathlib.Path(f).name}) needs a {b:,}-byte stack frame (more than {FRAME_WARN >> 20} '
                  f'MiB; the game still runs, please report it)', flush=True)
    except Exception as e:   # noqa: BLE001 - a report, never a failed build
        print(f'stack frames: not checked ({e})', flush=True)


LTO_LINK_FAILED = 3   # [UIT] exit code: everything compiled, only the ThinLTO link failed (tools/setup.py then
                      # builds again with the normal link)


def lto_retry_jobs(cpus):
    return max(1, cpus // 4)


def compile_then_link(run_ninja, lto, retry_jobs, check_objs=None, remake=None, reset_logs=None):
    """[UIT] Compile every object first (ninja target objs), then link, so a failed link can be told apart from a
    failed compile. A failed ThinLTO link (most often: not enough memory with many link jobs) is tried once more with
    a quarter of the jobs; when that fails too the exit code is LTO_LINK_FAILED. Returns the exit code.
    run_ninja(target) returns (exit code, its output).
    [UIT 0432] Damaged objects (a power cut during an earlier build, tools/obj_check.py): check_objs() checks and
    deletes them after the compile, and they are compiled again (at most twice). When ninja cannot read its own records
    (.ninja_log / .ninja_deps), reset_logs() removes them and the compile runs once more (everything is compiled again).
    When the link still fails, remake(output) deletes the objects that should define the missing symbols and returns
    them; they are compiled again and the link is tried once more, before any other fallback."""
    plain = run_ninja

    def run_ninja(target):   # (an exit code alone is taken too: no output to look at)
        r = plain(target)
        return (r, '') if isinstance(r, int) else r

    failed = 1

    def compile_all():
        reset = False
        for again in (False, True):
            rc, out = run_ninja('objs')
            if rc and reset_logs and not reset and ninja_log_trouble(out):
                print('The record of the last build could not be read (it was probably cut off by a power cut). '
                      'Building everything again to be safe; this takes longer than usual.', flush=True)
                reset_logs()
                reset = True
                rc, out = run_ninja('objs')
            if rc:
                print('Compiling failed: the lines above say which file and why.', flush=True)
                nonlocal failed
                failed = OWN_SOURCE_FAILED if own_source_failed(out) else 1   # [UIT 0562]
                return False
            bad = (check_objs(again) if again else check_objs()) if check_objs else []
            if not bad:
                return True
            names = f'{", ".join(f"{pathlib.Path(o).name}: {why}" for o, why in bad[:5])}{", ..." if len(bad) > 5 else ""}'
            if again:   # just made by the compiler: kept, the link decides (tools/obj_check.py verify keep)
                print(f'note: {len(bad)} file(s) look unusual right after they were made ({names}); going on.', flush=True)
                return True
            print(f'{len(bad)} file(s) from an earlier build that was interrupted were damaged; making them again '
                  f'({names}).', flush=True)
        return True
    if not compile_all():
        return failed
    rc, out = run_ninja(None)
    if rc and remake:
        again = remake(out)
        if again:
            print(f'The last step could not use {len(again)} file(s), most likely left damaged by an earlier build '
                  f'that was interrupted ({", ".join(pathlib.Path(o).name for o in again[:5])}'
                  f'{", ..." if len(again) > 5 else ""}). Making them again and trying once more...', flush=True)
            if not compile_all():
                return failed
            rc, out = run_ninja(None)
    if not rc:
        return 0
    # [UIT 0593] the game was still open: its file cannot be replaced. That is not a failed ThinLTO link, which would compile
    # the whole game again and leave the slower kind of link on.
    if 'failed to write output' in out and ('ermission denied' in out or 'eing used' in out):
        print('The new game file could not be saved because the game is still running (or another program has the file open). '
              'Close it and start this again: what was built so far is kept.', flush=True)
        return 1
    if not lto:
        print('Linking failed: the lines above say why.', flush=True)
        return 1
    print('The ThinLTO link failed (the lines above say why; most often it ran out of memory). '
          'Trying the link once more with fewer parallel jobs...', flush=True)
    retry_jobs()
    rc, out = run_ninja(None)
    if not rc:
        print('The ThinLTO link worked with fewer parallel jobs.', flush=True)
        return 0
    print('The ThinLTO link failed again.', flush=True)
    return LTO_LINK_FAILED


OWN_SOURCE_FAILED = 5   # [UIT 0562] exit code: only the project's own files did not compile (nothing in the game code is wrong)


def own_source_failed(out):
    """[UIT 0562] Every file that did not compile (ninja's "FAILED:" lines) is one of the project's own, not translated game
    code: translating the game again (tools/setup.py relift_unsplit) would take an hour and end at the same error."""
    objs = [w for l in out.splitlines() if l.startswith('FAILED:') for w in l.replace('\\', '/').split() if w.endswith('.o')]
    return bool(objs) and all('build/obj/' in o for o in objs)   # (the game's are in build/game/)


GEN_DAMAGED = 4   # [UIT 0432] exit code: translated game files are damaged (tools/setup.py translates them again)


def write_atomic(path, text):
    """[UIT 0432] The whole new file or the old one, also after a power cut: written beside, flushed, renamed."""
    tmp = path.with_name(path.name + '.new')
    with open(tmp, 'w', encoding='utf-8') as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    fsutil.replace_retry(tmp, path)


def damaged_sources(build, sources):
    """[UIT 0432] Generated C files that a power cut left as zeros (their size kept, the data lost): clang compiles such
    a file to an empty object without an error. Only files changed since the last check are read (the start and the
    end) and flushed to the disk; build/gen-records.json keeps the checked ones."""
    import json
    recf = build / 'gen-records.json'
    try:
        rec = json.loads(recf.read_text())
    except (OSError, ValueError):
        rec = {}
    bad, new = [], {}
    for p in sources:
        try:
            st = p.stat()
        except OSError:
            continue
        key, stamp = rel(p), [st.st_size, st.st_mtime_ns]
        if rec.get(key) == stamp:
            new[key] = stamp
            continue
        try:
            with open(p, 'rb') as f:
                head = f.read(4096)
                f.seek(max(0, st.st_size - 4096))
                tail = f.read()
            if not st.st_size or b'\0' in head or b'\0' in tail:
                bad.append(p)
                continue
            fd = os.open(p, os.O_RDWR | getattr(os, 'O_BINARY', 0))
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
            new[key] = stamp
        except OSError:
            pass   # checked again next time
    write_atomic(recf, json.dumps(new, separators=(',', ':')))
    return bad


def remove_leftovers(build):
    """[UIT 0432] clang writes each object to <name>-<number>.o.tmp and renames it when done: a build that was stopped
    leaves those behind."""
    for sub in ('obj', 'game'):
        for t in (build / sub).rglob('*.tmp') if (build / sub).is_dir() else ():
            try:
                t.unlink()
            except OSError:
                pass


def ninja_log_trouble(out):
    """[UIT 0432] ninja stopped because it could not read build/.ninja_log or build/.ninja_deps."""
    return any(l.startswith('ninja: error') and ('.ninja_log' in l or '.ninja_deps' in l or 'build log' in l
                                                  or 'deps log' in l) for l in out.splitlines())


def reset_ninja_logs(build):
    for n in ('.ninja_log', '.ninja_deps'):
        try:
            (build / n).unlink()
        except OSError:
            pass


def remake_for_link(out, gen, link_objs, build):
    """[UIT 0432] After a failed link: delete the objects that should define its missing symbols (tools/obj_check.py
    undefined_objects) and any object it named as broken. Returns the deleted ones."""
    import obj_check
    want, _ = obj_check.undefined_objects(out, gen)
    known = set(link_objs)
    gone = []
    for o in want:
        if o in known:
            try:
                (ROOT / o).unlink()
            except OSError:
                pass
            gone.append(o)
    obj_check.forget(build, gone)
    return gone


def run_limited(cmd, env, mask):
    """ninja on the first CPUs of the mask at below-normal priority. [UIT 0432] Its output goes to the console as
    before and is also returned, (exit code, output), so a failed link can be looked at."""
    import ctypes
    CREATE_SUSPENDED, BELOW_NORMAL_PRIORITY_CLASS = 0x4, 0x4000
    p = subprocess.Popen(cmd, env=env, creationflags=CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    handle = int(p._handle)
    if not ctypes.windll.kernel32.SetProcessAffinityMask(handle, ctypes.c_size_t(mask)):
        p.kill()
        sys.exit('SetProcessAffinityMask failed')
    ctypes.windll.ntdll.NtResumeProcess(handle)
    out = tee(p.stdout)   # (read to the end first: a full pipe would stop ninja)
    return p.wait(), out


def tee(stream, keep=4 << 20):
    """Copies a child's output to ours as it comes, line by line; returns the last `keep` characters of it."""
    import collections
    out, size = collections.deque(), 0
    for raw in iter(stream.readline, b''):
        line = raw.decode('utf-8', 'replace')
        sys.stdout.write(line)
        sys.stdout.flush()
        out.append(line)
        size += len(line)
        while size > keep and len(out) > 1:
            size -= len(out.popleft())
    stream.close()
    return ''.join(out)


if __name__ == '__main__':
    main()
