#include "fit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static int near(float a, float b) { return fabsf(a - b) < 0.0001f; }

int main(void) {
    float su = 0, sv = 0, ou = 0, ov = 0, px = 0, py = 0;

    /* Legacy contain: a 2:1 image in a 4:3 output keeps its whole picture
     * and bands above and below. */
    hwe_fit_uv(HWE_FIT_CONTAIN, 100, 50, 400, 300, &su, &sv, &ou, &ov);
    CHECK(near(su, 1) && near(sv, 1) && near(ou, 0) && near(ov, 0));
    hwe_fit_pos(HWE_FIT_CONTAIN, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 1) && near(py, 2.0f / 3.0f));

    /* Zoom (cover): full height, horizontal crop, centered. */
    hwe_fit_uv(HWE_FIT_ZOOM, 100, 50, 400, 300, &su, &sv, &ou, &ov);
    CHECK(su < 1 && near(sv, 1) && ou > 0 && near(ov, 0));
    hwe_fit_pos(HWE_FIT_ZOOM, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 1) && near(py, 1));

    /* Stretch: full texture over the full output. */
    hwe_fit_uv(HWE_FIT_STRETCH, 100, 50, 400, 300, &su, &sv, &ou, &ov);
    CHECK(near(su, 1) && near(sv, 1) && near(ou, 0) && near(ov, 0));
    hwe_fit_pos(HWE_FIT_STRETCH, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 1) && near(py, 1));

    /* Fill horizontal: full width, bands above and below on a 4:3 output. */
    hwe_fit_uv(HWE_FIT_FILL_H, 100, 50, 400, 300, &su, &sv, &ou, &ov);
    CHECK(near(su, 1) && near(sv, 1) && near(ou, 0) && near(ov, 0));
    hwe_fit_pos(HWE_FIT_FILL_H, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 1) && near(py, 2.0f / 3.0f));

    /* Fill vertical: full height, horizontal crop. */
    hwe_fit_uv(HWE_FIT_FILL_V, 100, 50, 400, 300, &su, &sv, &ou, &ov);
    CHECK(su < 1 && near(sv, 1) && ou > 0 && near(ov, 0));
    hwe_fit_pos(HWE_FIT_FILL_V, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 1) && near(py, 1));

    /* Actual: a small texture is centered at 1:1. */
    hwe_fit_pos(HWE_FIT_ACTUAL, 100, 50, 400, 300, &px, &py);
    CHECK(near(px, 0.25f) && near(py, 50.0f / 300.0f));

    /* Video mapping: fill horizontal crops on a wide output, bands on a tall
     * one; stretch drops the aspect; actual from a bigger window shrinks. */
    {
        int keep = 0;
        double zoom = 0, pan = 0;
        hwe_fit_video(HWE_FIT_FILL_H, 100, 50, 400, 100, &keep, &zoom, &pan);
        CHECK(keep == 1 && zoom > 0 && pan == 1);
        hwe_fit_video(HWE_FIT_FILL_H, 100, 50, 100, 400, &keep, &zoom, &pan);
        CHECK(keep == 1 && near(zoom, 0) && pan == 0);
        hwe_fit_video(HWE_FIT_STRETCH, 100, 50, 400, 300, &keep, &zoom, &pan);
        CHECK(keep == 0);
        hwe_fit_video(HWE_FIT_ACTUAL, 100, 50, 400, 300, &keep, &zoom, &pan);
        CHECK(keep == 1 && zoom < 0);
        hwe_fit_video(HWE_FIT_ZOOM, 100, 50, 400, 300, &keep, &zoom, &pan);
        CHECK(keep == 1 && pan == 1);
    }

    /* A zero size still lets stretch drop the aspect, and the other modes
     * stay neutral until mpv reports the real size. */
    {
        int keep = -1;
        double zoom = -1, pan = -1;
        hwe_fit_video(HWE_FIT_STRETCH, 0, 0, 100, 100, &keep, &zoom, &pan);
        CHECK(keep == 0);
        hwe_fit_video(HWE_FIT_ZOOM, 0, 0, 100, 100, &keep, &zoom, &pan);
        CHECK(keep == 1 && near(zoom, 0) && near(pan, 0));
        /* The same mode with the size that arrives later is recomputed, not
         * kept from an earlier file. */
        hwe_fit_video(HWE_FIT_FILL_H, 100, 50, 400, 100, &keep, &zoom, &pan);
        {
            double first = zoom;
            hwe_fit_video(HWE_FIT_FILL_H, 100, 200, 400, 100, &keep, &zoom, &pan);
            CHECK(!near(first, zoom));
        }
    }

    /* Names and parsing. */
    CHECK(hwe_fit_parse("stretch") == HWE_FIT_STRETCH);
    CHECK(hwe_fit_parse("fitHeight") == HWE_FIT_FILL_V);
    CHECK(hwe_fit_parse("fitWidth") == HWE_FIT_FILL_H);
    CHECK(hwe_fit_parse("") == HWE_FIT_CONTAIN);
    CHECK(hwe_fit_parse("nope") == -1);
    CHECK(strcmp(hwe_fit_name(HWE_FIT_STRETCH), "stretch") == 0);
    CHECK(strcmp(hwe_fit_name(99), "contain") == 0);

    if (!failures) printf("ok - fit math\n");
    return failures ? 1 : 0;
}
