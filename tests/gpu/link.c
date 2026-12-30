/* contract/gpu_link: an executable links the selected backend and its SDK
 * (ADR-013 Decision 1). Its entry points are stubs until #107 replaces this
 * with the instance tests. */
#include "src/gpu/api.h"
#include "tests/check.h"

static int instance_create_is_stubbed(void) {
    GpuInstance *instance = NULL;
    EXPECT(gpu_instance_create(NULL, engine_default_allocator(), NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_instance_create(&instance, NULL, NULL, 0), ENGINE_RESULT_INVALID_ARGUMENT);
    EXPECT(gpu_instance_create(&instance, engine_default_allocator(), NULL, 0), ENGINE_RESULT_NOT_SUPPORTED);
    CHECK(instance == NULL, "expected no instance");
    return 0;
}

int main(void) {
    const TestCase tests[] = {{"gpu_instance_create", instance_create_is_stubbed}};
    return RUN_TESTS(tests);
}
