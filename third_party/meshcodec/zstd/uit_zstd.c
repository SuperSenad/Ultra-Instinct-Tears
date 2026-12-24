/* zstd's own single-file decoder (zstddeclib.c, made with zstd's build/single_file_libs/create_single_file_decoder.sh from
 * commit c5926fb, the one MeshCodec uses), and the one thing MeshCodec needs from inside it. */
#include "zstddeclib.c"
void uit_zstd_reset_rep(ZSTD_DCtx *dctx) { ZSTD_memcpy(dctx->entropy.rep, repStartValue, sizeof(repStartValue)); }
size_t uit_zstd_dctx_size(void) { return sizeof(ZSTD_DCtx); }
