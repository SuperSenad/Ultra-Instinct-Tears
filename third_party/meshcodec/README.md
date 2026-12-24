# uit-meshcodec

A small program that unpacks the game's model files, used by the armor viewer in the save editor. It is a program of its own:
the launcher starts it, hands it a file from your own game and reads back the result.

- `src/`: [MeshCodec](https://github.com/dt-12345/MeshCodec) by dt-12345 (commit b360095), GPL-2.0, see `LICENSE`. One change: the
  lines that reach inside zstd go through `zstd/uit_zstd.c` (`src/mc_Zstd.cpp`, `src/mc_Codec.cpp`, `src/mc_MeshCodec.cpp`,
  `src/include/mc_Zstd.h`). Parts of it are based on
  [meshoptimizer](https://github.com/zeux/meshoptimizer) by Arseny Kapoulkine (MIT).
- `zstd/`: the decoder of [zstd](https://github.com/facebook/zstd) by Meta in one file (commit c5926fb), BSD, see `zstd/LICENSE`.
- `main.cpp`, `shim/`: written for UIT, GPL-2.0 as well.

UIT itself is GPL-3.0-or-later. The two are separate programs that come in one download.
