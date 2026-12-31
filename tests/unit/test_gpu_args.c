/* The numbers-only checks every GPU backend shares (GPU-123, checks 3 and 4):
 * no device, and no buffer above 4 GiB. */

#include "src/gpu/args.h"
#include "tests/check.h"

static int draw_fits(void) {
    const EngineResult ok = ENGINE_RESULT_SUCCESS, ia = ENGINE_RESULT_INVALID_ARGUMENT,
                       ns = ENGINE_RESULT_NOT_SUPPORTED;
    /* The last vertex needs only `end` bytes, not a whole stride. */
    EXPECT(gpu_draw_fits(3, 20, 8, 48), ok);
    EXPECT(gpu_draw_fits(3, 20, 8, 47), ia);
    EXPECT(gpu_draw_fits(1, 2048, 2048, 2048), ok);
    /* A last byte of UINT32_MAX passes; one more is NOT_SUPPORTED. */
    EXPECT(gpu_draw_fits(536870912u, 8, 7, UINT64_MAX), ok);
    EXPECT(gpu_draw_fits(536870912u, 8, 8, UINT64_MAX), ns);
    /* The largest product does not wrap, and not fitting comes first. */
    EXPECT(gpu_draw_fits(UINT32_MAX, GPU_VERTEX_MAX_STRIDE, GPU_VERTEX_MAX_STRIDE, UINT64_MAX), ns);
    EXPECT(gpu_draw_fits(UINT32_MAX, GPU_VERTEX_MAX_STRIDE, GPU_VERTEX_MAX_STRIDE, UINT32_MAX), ia);
    return 0;
}

int main(void) {
    const TestCase tests[] = {{"gpu_draw_fits", draw_fits}};
    return RUN_TESTS(tests);
}
