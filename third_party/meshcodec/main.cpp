// uit-meshcodec: unpacks one MeshCodec file (.bfres.mc) from standard input to standard output. A program of its own, run by the
// Ultra Instinct Tears launcher for the armor viewer of the save editor. It reads and writes no files.
// Copyright (C) 2026 Ultra Instinct Tears contributors. GPL-2.0, like MeshCodec (LICENSE).
// Exit code: 0 unpacked (the size must also be right: MeshCodec leaves with 0 when its own memory runs out), 1 not such a file or damaged, 2 out of memory.
#include <stdio.h>
#include <stdlib.h>
#include "src/mc_MeshCodec.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
void operator delete(void *p) noexcept { free(p); }          // (the virtual destructors name them; nothing is ever deleted)
void operator delete(void *p, size_t) noexcept { free(p); }
int main() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY), _setmode(_fileno(stdout), _O_BINARY);
#endif
    size_t n = 0, cap = 1 << 20;
    unsigned char *in = (unsigned char *)malloc(cap + 64);
    if (!in) return 2;
    while (size_t got = fread(in + n, 1, cap - n, stdin)) {
        n += got;
        if (n < cap) continue;
        if (cap >= 64u << 20) return 1;
        unsigned char *q = (unsigned char *)realloc(in, cap * 2 + 64);
        if (!q) return 2;
        in = q, cap *= 2;
    }
    if (n < sizeof(mc::ResMeshCodecPackageHeader)) return 1;
    memset(in + n, 0, 64);
    auto *h = reinterpret_cast<const mc::ResMeshCodecPackageHeader *>(in);
    if (h->magic != mc::ResMeshCodecPackageHeader::cMagic) return 1;
    size_t size = h->GetDecompressedSize();
    if (!size || size > 256u << 20) return 1;
    const size_t work = 0x10000000;   // more than any of the game's files asks for; only the part used is ever touched
    void *mem = malloc(work), *out = calloc(1, size + 4096);
    if (!mem || !out) return 2;
    if (!mc::DecompressMC(out, size, in, n, mem, work)) return 1;
    return fwrite(out, 1, size, stdout) == size && !fflush(stdout) ? 0 : 2;
}
