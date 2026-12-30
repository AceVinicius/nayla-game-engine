/* contract/gpu_link: an executable links the selected backend and its SDK
 * (ADR-013 Decision 1). Its entry points are stubs until #107 replaces this
 * with the instance tests. */
#include "src/gpu/api.h"
#include "tests/check.h"

/* GPU-015: the out is poisoned before each failing call, so a missed reset
 * shows. The address is never dereferenced. */
static char poison;

#define EXPECT_RESET(call, code) \
    do { \
        instance = (GpuInstance *)(void *)&poison; \
        EXPECT(call, code); \
        CHECK(instance == NULL, #call " did not reset its out"); \
    } while (0)

static int instance_create_is_stubbed(void) {
    GpuInstance *instance;
    EXPECT(gpu_instance_create(NULL, engine_default_allocator(), NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_RESET(gpu_instance_create(&instance, NULL, NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT_RESET(gpu_instance_create(&instance, engine_default_allocator(), NULL, 0), ENGINE_RESULT_NOT_SUPPORTED);
    return 0;
}

int main(void) {
    const TestCase tests[] = {{"gpu_instance_create", instance_create_is_stubbed}};
    return RUN_TESTS(tests);
}
