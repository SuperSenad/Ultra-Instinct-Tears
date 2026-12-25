# Releasing Ultra Instinct Tears

The launcher's **About > Install update** asks GitHub for the newest release of
`SuperSenad/Ultra-Instinct-Tears` (the "latest" release; pre-releases only when
**Advanced > Updates and reports > Include pre-releases** is on), compares its tag
with the installed version, shows the release notes as "What's new" and, on
Install, downloads the release's source zip, checks it and installs it exactly
like a zip chosen by hand (the launcher asks first whether to back up the game; rebuild, rollback on failure).

So a release needs three things, all checked by the updater (the installer and RecompLauncher files below are extras):

| What | Rule |
|---|---|
| Tag | `vX.Y.Z`, or `vX.Y.Z-rc1` etc. for a pre-release (marked *pre-release* on GitHub). Other tags are ignored. |
| Small release | [UIT 0597] A small release after `1.3.4` is called `1.3.4-1`, and its tag is `v1.3.4-1-g<short commit>`. Updaters up to 1.3.4 take a bare `v1.3.4-1` for a pre-release of 1.3.4 and would never offer it; this form they read as newer. The launcher shows it as `1.3.4-1`. |
| Asset | `UltraInstinctTears-src.zip`, made by `tools/make_source_zip.py` on the tagged commit. Its `VERSION.txt` must name the tag's version (the updater refuses a mismatch). |
| Checksum | `UltraInstinctTears-src.zip.sha256` next to it (written by the same script). Optional, but without it only the size is checked. |
| Installer | `UltraInstinctTears-Setup.exe` (and its `.sha256`), made by `make_source_zip.py --setup`: the Windows launcher with the zip inside. It's what a new player downloads; the updater ignores it. [UIT 0495] From test build 6 of 1.1.0 on it **is** attached to every release, uploaded first so it is the top asset, and the notes start with `## Download and run the installer`. The fixed release tagged `installer` stays for the README's first link (`releases/download/installer/UltraInstinctTears-Setup.exe`); replace its file only with an installer made from a full release. When it starts it asks GitHub for the newest release (the Latest one; pre-releases only if the installer was itself made from a newer test build) and installs that instead of the copy inside it, after checking the SHA-256. Offline, or when anything is wrong, it installs the copy inside it. So the installer only needs replacing when the installer itself changes. |
| RecompLauncher | `UltraInstinctTears-v<version>-Windows-x64.zip` (and its `.sha256`), made by `make_source_zip.py --setup` through `tools/make_rl_zip.py`: the source package with `recomplauncher.json` and the Windows launcher (`UltraInstinctTearsLauncher.exe`, with its helper `uit-meshcodec.exe`) at the top, no folder around it. [UIT 0541] It's what RecompLauncher (recomplauncher.com) installs; it never runs the installer, and runs the launcher with `--prepare` to build the game (see `recomplauncher.json`, `docs/` of https://github.com/elripalda/RecompLauncher). The updater and the installer ignore it. Attach it to every release; `tools/check_recomplauncher.py` checks the manifest (run it with `jsonschema` installed so the schema is checked too). |
| Launcher's SDL | [UIT 0542] Build the release launcher with the builder's own SDL3: do not pass `--sdl` to `make_source_zip.py --setup` (it refuses it) or to `tools/build_installer.py`. Another SDL3 build can lack GNU libiconv and the Windows Gaming Input joystick backend, which made the first 1.2.1 launcher about 1.2 MB smaller. `tools/build_installer.py` stops if the launcher it packs has neither `libiconv_open` nor `SDL_WGI_JoystickDriver` in it. |

## Steps (v1.0.0 as the example)

1. Everything committed, tests green:
   ```
   python3 tools/tests/test_update.py
   python3 tools/tests/test_update_github.py
   python3 tools/tests/test_update_curl.py
   python3 tools/test_launcher.py build/launcher/ultrainstincttears-launcher
   python3 tools/test_installer.py build/launcher/ultrainstincttears-launcher
   python3 tools/tests/test_recomplauncher.py build/launcher/ultrainstincttears-launcher
   python3 tools/tests/test_check_recomplauncher.py
   ```
2. Tag the commit (annotated):
   ```
   git tag -a v1.0.0 -m "Ultra Instinct Tears 1.0.0"
   ```
3. Make the package on the tag (the version comes from the tag):
   ```
   python3 tools/make_source_zip.py --out dist --setup
   ```
   It writes `dist/UltraInstinctTears-src.zip` and `dist/UltraInstinctTears-src.zip.sha256`
   and prints both. `--setup` also builds `dist/UltraInstinctTears-Setup.exe` and its `.sha256`
   (tools/build_installer.py; on Linux pass the cross compiler as for build_launcher:
   `--cxx "<clang> --driver-mode=g++" --rc "<llvm-windres> --target=pe-x86-64"`). Test the
   installer with `python3 tools/test_installer.py <linux launcher>`. Check: `cd dist && sha256sum -c UltraInstinctTears-src.zip.sha256`
   and `python3 tools/update.py scan --file dist/UltraInstinctTears-src.zip`
   (it must say `1.0.0`). `--setup` also wrote `dist/UltraInstinctTears-v1.0.0-Windows-x64.zip` and its `.sha256` (`recomplauncher.json` and the launcher at the top).
4. Push the tag (`git push origin v1.0.0`) and create the release on GitHub from it:
   - title `Ultra Instinct Tears 1.0.0`;
   - the notes start with the installer: after the `# ` title and a one-paragraph summary, the first section is `## Download and run the installer` with the steps for `UltraInstinctTears-Setup.exe`; the source zip comes lower down as the alternative (check_release_notes.py refuses notes without it);
   - the notes are what the launcher shows as "What's new": a `# ` title, a one-paragraph
     summary and a short list first (the dialog shows the top, cut at a paragraph; the rest
     is on the release page). Each paragraph and list item is one long line (no hard
     wraps), sections start with `## `, and the text is plain ASCII (older launchers show
     other characters as "?"). Check with `python3 tools/check_release_notes.py notes.md
     --preview`, or pass `--notes notes.md` to make_source_zip, which refuses to make the
     package while the notes fail;
   - attach `UltraInstinctTears-Setup.exe` first, then its `.sha256`, the zip and the zip's `.sha256`, then `UltraInstinctTears-v<version>-Windows-x64.zip` and its `.sha256`, from `dist/` (the release's zip must carry a checksum, because the installer refuses a package it can't check);
   - tick *Set as a pre-release* for `-rc` tags, *Set as the latest release* otherwise.
5. Check from a game folder with an older version: About > Install update should
   say `Update available: v1.0.0`.

Do not replace the zip of a published release: launchers that already saw the
old checksum will refuse the new file. Make a new tag (v1.0.1) instead.

## While the repository is private

The public API answers 404, and Install update says "no published release found
... the repository may still be private" and carries on with local zips. To test
against the private repository, give the launcher a fine-grained token with
read-only *Contents* access to this one repository, either as the environment
variable `UIT_GITHUB_TOKEN` or as one line in `updates\github-token.txt` in the
game folder. It is never written to the cfg (problem reports include the cfg) or
to any log. Delete it when you are done testing.

## Testing without GitHub

`UIT_UPDATE_API=http://127.0.0.1:PORT` points the updater at another API
(`tools/tests/mock_github.py` is a small stand-in used by the tests), and
**Advanced > More updates and report settings > GitHub repository for updates** (`owner/name`)
checks a fork.

## HTTPS on the player's PC

The launcher runs the updater with the package's `deps\python\python.exe`
(`TOTK_LAUNCHER_PYTHON` overrides it, else `py -3`). That is a full python.org
copy from the builder package: it has `_ssl.pyd` with `libssl-3.dll` /
`libcrypto-3.dll` and trusts the Windows certificate store. A fresh Windows may
not have fetched GitHub's root yet (it downloads roots when first needed, which
Python does not trigger), and an overriding Python may have no `ssl` at all; in
both cases the updater switches to Windows' own `System32\curl.exe` (Windows 10
1803 and later), which checks the certificate with Windows itself and fetches a
missing root, and the download log says so. Verification is never turned off;
the token goes to curl on stdin (`--config -`), never on its command line, and
never across a redirect. Tests: `UIT_UPDATE_HTTP=curl|python` forces one way,
`UIT_UPDATE_CURL` names the curl to use (`tools/tests/test_update_curl.py`).
