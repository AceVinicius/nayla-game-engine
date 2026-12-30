/* One invalid Vulkan call through the backend's own instance. The test policy
 * must turn it into a FAIL that prints the message, so this program is expected
 * to exit 1 (contract/gpu_validation_error, GPU-022). */

#include "src/gpu/vulkan/instance.h"
#include "tests/gpu/gpu_test.h"

int main(void) {
    GpuTestLog log = {0};
    if (gpu_test_log_init(&log) != 0) {
        return GPU_TEST_FAIL;
    }
    GpuInstance *instance = NULL;
    const int status = gpu_test_open(&instance, &log);
    if (status != GPU_TEST_PASS) {
        return status;
    }
    /* Not a VkFormat: VUID-vkGetPhysicalDeviceFormatProperties-format-parameter. */
    VkFormatProperties properties;
    vkGetPhysicalDeviceFormatProperties(instance->adapters[0].physical_device, (VkFormat)0x7FFFFFFE, &properties);
    gpu_instance_destroy(instance); /* logs what is still queued */
    return gpu_test_verdict(&log, GPU_TEST_PASS);
}
