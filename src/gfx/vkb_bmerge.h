// [UIT 0520] Barrier merge (UIT 0478): whether a pass end leaves the "clean full barrier" state (backend_vk.c g_bm_cb)
// in place. A game barrier inside a pass may only be merged into the pass while no GPU write outside a pass has been
// recorded after the last full barrier in this command buffer; a pass end is followed by what ended it, and most of
// those write outside a pass (a dispatch, a copy, an update the old way), so those ends drop the state. Kept by:
//   - the ends that only change targets, sampled targets or image layouts, or bring pools up to date with their own
//     barriers (end_keeps);
//   - the end before a draw that reads bytes of a uniform update the pass kept (UIT 0518 overlays, ub_early): what follows
//     it is the copies of the pending updates, between two full barriers (ubov_flush), then the draw.
// The pending copies of any end (ubov_flush) report how they ended: UBF_NONE nothing recorded, UBF_TAIL copies with the
// full barrier after them as the last command, UBF_OPEN commands without that barrier (then the state is dropped
// whatever the end). Pure rule: box test tools/tests/test_bmerge.c.
#pragma once
enum { UBF_NONE, UBF_TAIL, UBF_OPEN };
static inline int bm_after_end(int end_keeps, int ub_early, int flush) {
    if (flush == UBF_OPEN) return 0;
    return end_keeps || ub_early;
}
