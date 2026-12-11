/* [UIT 0492] HDR10's numbers (src/vk/hdr_math.h) against published values: PQ code values of ITU-R BT.2100 / BT.2408
 * (100, 203, 1000, 10000 nits), the 10-bit codes, round trips, the encode of known test colours (white, black, mid-grey
 * and the primaries at the HUD's white and the peak), the settings' ranges and the screenshot conversion.
 *   cc -O1 -Wall -Isrc/vk tools/tests/test_hdr.c -lm -o /tmp/t/hdr && /tmp/t/hdr */
#include <stdio.h>
#include "hdr_math.h"

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)
#define NEAR(a, b, e) (fabs((a) - (b)) <= (e))
static int code10(double e) { return (int)lround(e * 1023.0); }

int main(void) {
    // PQ: published signal values (BT.2100 table; BT.2408 reference white 203 nits = 58 %)
    CHECK(uit_pq_encode(0) < 1e-6 && code10(uit_pq_encode(0)) == 0);   // c1^m2: 7.3e-7, code 0
    CHECK(NEAR(uit_pq_encode(100), 0.50808, 2e-4));
    CHECK(NEAR(uit_pq_encode(203), 0.58069, 2e-4));
    CHECK(NEAR(uit_pq_encode(1000), 0.75183, 2e-4));
    CHECK(NEAR(uit_pq_encode(10000), 1.0, 1e-12));
    // 10-bit full-range codes (as an A2B10G10R10 swapchain stores them)
    CHECK(code10(uit_pq_encode(100)) == 520);
    CHECK(code10(uit_pq_encode(203)) == 594);
    CHECK(code10(uit_pq_encode(1000)) == 769);
    CHECK(code10(uit_pq_encode(10000)) == 1023);
    for (double n = 0.01; n <= 10000; n *= 1.7) CHECK(NEAR(uit_pq_decode(uit_pq_encode(n)), n, n * 1e-9 + 1e-9));
    for (double n = 1; n < 10000; n *= 1.3) CHECK(uit_pq_encode(n * 1.01) > uit_pq_encode(n));   // monotonic
    CHECK(uit_pq_encode(20000) == 1.0 && uit_pq_encode(-5) == uit_pq_encode(0));
    // the matrices: white stays white, and they invert each other
    double w[3] = {1, 1, 1}, r[3];
    uit_mat3(kUit709to2020, w, r);
    for (int k = 0; k < 3; k++) CHECK(NEAR(r[k], 1.0, 1e-3));
    double red[3] = {1, 0, 0}, back[3];
    uit_mat3(kUit709to2020, red, r); uit_mat3(kUit2020to709, r, back);
    CHECK(NEAR(back[0], 1, 2e-3) && NEAR(back[1], 0, 2e-3) && NEAR(back[2], 0, 2e-3));
    CHECK(NEAR(r[0], 0.6274, 1e-9) && NEAR(r[1], 0.0691, 1e-9) && NEAR(r[2], 0.0164, 1e-9));   // BT.2087's first column
    // test colours through the encode (HUD white 203 nits, peak 1000)
    double o[3];
    uit_hdr_encode_px(w, 0, 203, 1000, NULL, NULL, o);                 // the HUD's white
    for (int k = 0; k < 3; k++) CHECK(code10(o[k]) == 594 || code10(o[k]) == 593);
    double sw[3] = {1, 1, 1};
    uit_hdr_encode_px(sw, 1, 203, 1000, NULL, NULL, o);                // an SDR (menu, movie) white byte: the same
    for (int k = 0; k < 3; k++) CHECK(code10(o[k]) == 594 || code10(o[k]) == 593);
    double bk[3] = {0, 0, 0};
    uit_hdr_encode_px(bk, 1, 203, 1000, NULL, NULL, o);
    for (int k = 0; k < 3; k++) CHECK(code10(o[k]) == 0);
    double hi[3] = {50, 50, 50};                                       // a highlight far above the peak: capped there
    uit_hdr_encode_px(hi, 0, 203, 1000, NULL, NULL, o);
    for (int k = 0; k < 3; k++) CHECK(code10(o[k]) == 769);
    double five[3] = {1000.0 / 203, 1000.0 / 203, 1000.0 / 203};      // exactly the peak
    uit_hdr_encode_px(five, 0, 203, 1000, NULL, NULL, o);
    for (int k = 0; k < 3; k++) CHECK(NEAR(uit_pq_decode(o[k]), 1000, 5));
    double grey[3] = {0.18, 0.18, 0.18};                               // mid-grey: 0.18 x 203 = 36.5 nits
    uit_hdr_encode_px(grey, 0, 203, 1000, NULL, NULL, o);
    CHECK(NEAR(uit_pq_decode(o[1]), 0.18 * 203, 0.1));
    double sred[3] = {1, 0, 0};                                        // the sRGB red primary in Rec. 2020 at 203 nits
    uit_hdr_encode_px(sred, 1, 203, 1000, NULL, NULL, o);
    CHECK(NEAR(uit_pq_decode(o[0]), 0.6274 * 203, 0.2) && NEAR(uit_pq_decode(o[1]), 0.0691 * 203, 0.05) &&
          NEAR(uit_pq_decode(o[2]), 0.0164 * 203, 0.02));
    // the colour profile in linear light: neutral is exact, mid-grey answers like the SDR pass at mid-grey
    float n4[4] = {0, 1, 1, 1}, z4[4] = {0, 0, 0, 0};
    double c[3] = {0.3, 0.7, 2.5}, c0[3] = {0.3, 0.7, 2.5};
    uit_hdr_grade(c, n4, z4);
    for (int k = 0; k < 3; k++) CHECK(NEAR(c[k], c0[k], 1e-12));
    float br[4] = {0.1f, 1, 1, 1};
    double g[3] = {uit_srgb_decode(0.5), uit_srgb_decode(0.5), uit_srgb_decode(0.5)};
    uit_hdr_grade(g, br, z4);
    CHECK(NEAR(uit_srgb_encode(g[0]), 0.6, 0.02));                    // SDR: 0.5 + 0.1
    float ct[4] = {0, 1.5f, 1, 1};
    double m[3] = {0.18, 0.18, 0.18};
    uit_hdr_grade(m, ct, z4);
    CHECK(NEAR(m[0], 0.18, 1e-12));                                   // contrast keeps mid-grey
    float sa[4] = {0, 1, 0, 1};
    double s[3] = {0.8, 0.2, 0.1};
    uit_hdr_grade(s, sa, z4);
    CHECK(NEAR(s[0], s[1], 1e-12) && NEAR(s[1], s[2], 1e-12));         // saturation 0: grey
    float gm[4] = {0, 1, 1, 1.2f};
    double one[3] = {1, 1, 1};
    uit_hdr_grade(one, gm, z4);
    CHECK(NEAR(one[0], 1, 1e-12));                                    // gamma keeps the white
    // settings
    CHECK(uit_hdr_parse(UIT_HDR_PEAK, NULL) == 1000 && uit_hdr_parse(UIT_HDR_GAME, "-") == 203);
    CHECK(uit_hdr_parse(UIT_HDR_PEAK, "50") == 400 && uit_hdr_parse(UIT_HDR_UI, "9999") == 500);
    double v[UIT_HDR_N] = {1000, 203, 203, 70};
    float sup[4];
    uit_hdr_support(v, sup);
    CHECK(NEAR(sup[0], 1, 1e-6) && NEAR(sup[1], 1000.0 / 203, 1e-5) && NEAR(sup[2], 0.7, 1e-6));
    v[UIT_HDR_PEAK] = 400, v[UIT_HDR_GAME] = 500;
    uit_hdr_support(v, sup);
    CHECK(sup[1] == 1.0f);                                             // a peak below paper white: no extension
    CHECK(UIT_HDR_SUPPORT_OFF % 16 == 0 && UIT_HDR_SUPPORT_OFF >= 1392);   // past the translator's 1392 bytes, std140
    // screenshots: the HUD's white back to 255, black to 0, a highlight clipped, the a2r order
    uint8_t px[3];
    uint32_t wv = 594u | 594u << 10 | 594u << 20;
    uit_hdr_px_to_srgb8(wv, 0, 203, px);
    CHECK(px[0] >= 254 && px[1] >= 254 && px[2] >= 254);
    uit_hdr_px_to_srgb8(0, 0, 203, px);
    CHECK(px[0] == 0 && px[1] == 0 && px[2] == 0);
    uit_hdr_px_to_srgb8(769u | 769u << 10 | 769u << 20, 0, 203, px);
    CHECK(px[0] == 255);
    double mg[3] = {0.5, 0.5, 0.5};                                     // an SDR mid byte round trip
    uit_hdr_encode_px(mg, 1, 203, 1000, NULL, NULL, o);
    uint32_t pv = (uint32_t)code10(o[0]) | (uint32_t)code10(o[1]) << 10 | (uint32_t)code10(o[2]) << 20;
    uit_hdr_px_to_srgb8(pv, 0, 203, px);
    CHECK(abs(px[0] - 128) <= 2 && abs(px[1] - 128) <= 2 && abs(px[2] - 128) <= 2);
    double rr[3] = {1, 0, 0};
    uit_hdr_encode_px(rr, 1, 203, 1000, NULL, NULL, o);
    uint32_t rv = (uint32_t)code10(o[0]) | (uint32_t)code10(o[1]) << 10 | (uint32_t)code10(o[2]) << 20;
    uint32_t rv_a2r = (uint32_t)code10(o[2]) | (uint32_t)code10(o[1]) << 10 | (uint32_t)code10(o[0]) << 20;
    uit_hdr_px_to_srgb8(rv, 0, 203, px);
    CHECK(px[0] >= 250 && px[1] <= 8 && px[2] <= 8);
    uit_hdr_px_to_srgb8(rv_a2r, 1, 203, px);
    CHECK(px[0] >= 250 && px[1] <= 8 && px[2] <= 8);
    printf(fails ? "%d failed\n" : "ok: HDR10 numbers (PQ, BT.2020, encode, profiles, settings, screenshots)\n", fails);
    return fails != 0;
}
