/* [UIT 0482] Field of view setting (src/host/uit_fov.c).
 *   cc -O1 -Wall -Isrc/host tools/tests/test_fov.c src/host/uit_fov.c -o /tmp/t/fov && /tmp/t/fov */
#include <stdio.h>
#include <stdlib.h>
#include "uit_fov.h"

const int main_fov_patch = 1;
extern float totk_fov_factor;
static int fails;
#define CHECK(x) do { if (!(x)) { fails++; printf("FAIL %d: %s\n", __LINE__, #x); } } while (0)

int main(void) {
    CHECK(uit_fov_parse(NULL) == 100 && uit_fov_parse("-") == 100 && uit_fov_parse("") == 100);
    CHECK(uit_fov_parse("120") == 120 && uit_fov_parse("70") == 70 && uit_fov_parse("140") == 140);
    CHECK(uit_fov_parse("69") == 100 && uit_fov_parse("141") == 100 && uit_fov_parse("12x") == 100 && uit_fov_parse("abc") == 100);
    setenv("TOTK_FOV", "130", 1);
    CHECK(uit_fov_get() == 130 && totk_fov_on() && totk_fov_factor > 1.299f && totk_fov_factor < 1.301f);
    uit_fov_set(100);
    CHECK(!totk_fov_on() && totk_fov_factor == 1.0f);
    uit_fov_set(500);
    CHECK(uit_fov_get() == 100);
    uit_fov_set(90);
    CHECK(totk_fov_on() && totk_fov_factor < 0.901f && uit_fov_available());
    printf("fov: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
