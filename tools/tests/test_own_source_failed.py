"""[UIT 0562] A compile failure in the project's own files is told apart from one in the translated game code: only the
latter may translate the game again without the split.  usage: python tools/tests/test_own_source_failed.py"""
import pathlib, sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import build_game as b  # noqa: E402
ok = True
def check(c, what):
    global ok
    print(('ok   ' if c else 'FAIL ') + what); ok &= bool(c)
own, game = 'FAILED: [code=1] build/obj/src_host_bench_live.o \n', 'FAILED: [code=1] build/game/main/main_966.o \n'
run = lambda out: b.compile_then_link(lambda t: (1, out), False, lambda: None)
check(run('x\n' + own + 'error\n') == b.OWN_SOURCE_FAILED, 'one of our files: its own exit code')
check(run(own + game) == 1 and run(game) == 1, 'game code failed too: as before')
check(run('') == 1 and b.compile_then_link(lambda t: 1, False, lambda: None) == 1, 'nothing known: as before')
sys.exit(0 if ok else 1)
