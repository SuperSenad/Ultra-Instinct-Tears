// [UIT 0029] Pool copies (backend_vk.c sync_gather): how far apart two runs of CPU-written pages may be and still be
// copied as one (pages in between copied from game memory too). Shared with tools/tests/test_shadow_pending.c.
#pragma once
#include <stddef.h>

// wb_pending: the pool has GPU writes in its device copy that are not in game memory yet (a submission not retired,
// so wb_merge has not run). Then the pages in between hold the GPU's bytes only in the copy: copied from game memory
// they would go back to what was there before, and wb_merge then writes the GPU's bytes into game memory as GPU writes
// (no generation): the copy stays stale for good. So only the CPU-written pages themselves (gap 0: adjacent ones
// merged). TOTK_VK_POOL_GAP_OLD=1 (development): the 0028 behaviour, 64 KiB always.
static inline size_t vkb_shadow_gap(int wb_pending, int old) { return wb_pending && !old ? 0 : 65536; }

// [UIT 0536] TOTK_VK_POOL_GAP_SNAP (Performance > Expert tuning > Memory pool copies > Copy only the written pages of memory pools, default On; 0 = as before).
// With frame ahead / early fence returns (0477 / 0449) a pool copy's runs are copied by the CPU from game memory into
// upload memory when recorded (run_put_gm), inside the translation thread's "write-watch scans" layer; the 64 KiB gap
// then makes the CPU copy up to 15 unwritten pages per gap, whose bytes the device copy already has. On: gap 0 there
// (only the written pages, adjacent ones merged), as the 0029 rule already does while GPU writes are pending. The
// pages left out are ones with no generation above the pool's stamp: the device copy is current there. Default On from
// tools/tests/test_ww_cost.c: 466 pools / 417 MiB, the looks took 1.02-1.30 ms with the gap and 0.37-0.54 ms without (two runs)
// (2.8-3.2 times fewer bytes); the page pass alone was 0.04-0.13 ms there, and a look after the 0249 prescan makes no
// write-watch call: the layer's time is mostly these copies.
static inline size_t vkb_shadow_gap_snap(int wb_pending, int old, int snap_copies, int gap_snap) {
    return snap_copies && gap_snap ? 0 : vkb_shadow_gap(wb_pending, old);
}
