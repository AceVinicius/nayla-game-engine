/* What every GPU test shares (ADR-013 Decision 5, GPU-021, GPU-022):
 *  - no adapter is a FAIL, unless NAYLA_TEST_NO_GPU is "1": then a skip (77);
 *  - in a Debug build a missing validation layer is a FAIL;
 *  - any error the backend logs, validation errors included, is a FAIL.
 * A test obtains its instance with gpu_test_open and ends with
 * gpu_test_verdict. */
#ifndef NAYLA_TESTS_GPU_TEST_H
#define NAYLA_TESTS_GPU_TEST_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gpu/api.h"
#include "tests/check.h"

#define GPU_TEST_PASS 0
#define GPU_TEST_FAIL 1
#define GPU_TEST_SKIP 77

/* How many records one expected error or warning leaves: none when its level is
 * compiled out (LOG-INV-13). */
#define GPU_TEST_ERROR_RECORDS (ENGINE_LOG_COMPILE_MIN_LEVEL <= ENGINE_LOG_LEVEL_ERROR ? 1u : 0u)
#define GPU_TEST_WARN_RECORDS  (ENGINE_LOG_COMPILE_MIN_LEVEL <= ENGINE_LOG_LEVEL_WARN ? 1u : 0u)

typedef struct {
    EngineLogSink sink;
    EngineLogger logger;
    uint32_t records, errors;
    char last[512]; /* the latest record's message, cut to fit */
} GpuTestLog;

static void gpu_test_log_write(const EngineLogSink *sink, const EngineLogRecord *record) {
    GpuTestLog *log = sink->user_data;
    log->records++;
    log->errors += record->level >= ENGINE_LOG_LEVEL_ERROR;
    snprintf(log->last, sizeof log->last, "%s", record->message);
    fprintf(stderr, "[%s] %s: %s\n", engine_log_level_name(record->level), record->subsystem, record->message);
}

static inline int gpu_test_log_init(GpuTestLog *log) {
    log->records = 0;
    log->errors = 0;
    log->sink = (EngineLogSink){gpu_test_log_write, NULL, log, ENGINE_LOG_LEVEL_WARN};
    CHECK_OK(engine_log_init(&log->logger, ENGINE_LOG_LEVEL_WARN));
    CHECK_OK(engine_log_add_sink(&log->logger, &log->sink));
    return 0;
}

/* Creates the instance with validation and prints every adapter's name.
 * GPU_TEST_PASS: *out is an instance with at least one adapter. Otherwise the
 * reason is printed, nothing is left alive, and the test exits with the value. */
static inline int gpu_test_open(GpuInstance **out, GpuTestLog *log) {
    *out = NULL;
    GpuInstance *instance = NULL;
    const EngineResult result = gpu_instance_create(&instance, engine_default_allocator(), &log->logger,
                                                    GPU_INSTANCE_VALIDATION);
    /* Only these two mean that no adapter was obtained (GPU-021). */
    if (result == ENGINE_RESULT_NOT_SUPPORTED ||
        (result == ENGINE_RESULT_SUCCESS && gpu_instance_get_adapter_count(instance) == 0)) {
        gpu_instance_destroy(instance);
        const char *declared = getenv("NAYLA_TEST_NO_GPU");
        if (declared && strcmp(declared, "1") == 0 && log->errors == 0) {
            printf("skip: no adapter was obtained (%s) and NAYLA_TEST_NO_GPU=1\n", engine_result_name(result));
            return GPU_TEST_SKIP;
        }
        fprintf(stderr, "✗ FAIL: no adapter was obtained (%s)\n", engine_result_name(result));
        return GPU_TEST_FAIL;
    }
    if (result != ENGINE_RESULT_SUCCESS) {
        fprintf(stderr, "✗ FAIL: gpu_instance_create returned %s\n", engine_result_name(result));
        return GPU_TEST_FAIL;
    }
#ifndef NDEBUG
    if (!gpu_instance_is_validation_active(instance)) {
        fprintf(stderr, "✗ FAIL: validation is not active in a Debug build (GPU-022)\n");
        gpu_instance_destroy(instance);
        return GPU_TEST_FAIL;
    }
#endif
    printf("validation: %s\n", gpu_instance_is_validation_active(instance) ? "active" : "not active");
    for (uint32_t i = 0; i < gpu_instance_get_adapter_count(instance); i++) {
        GpuAdapterInfo info;
        if (gpu_adapter_get_info(gpu_instance_get_adapter(instance, i), &info) != ENGINE_RESULT_SUCCESS) {
            fprintf(stderr, "✗ FAIL: gpu_adapter_get_info(%u)\n", (unsigned)i);
            gpu_instance_destroy(instance);
            return GPU_TEST_FAIL;
        }
        printf("adapter %u: %s (type %d, vendor 0x%04x, device 0x%04x)\n", (unsigned)i, info.name, (int)info.type,
               (unsigned)info.vendor_id, (unsigned)info.device_id);
    }
    fflush(stdout);
    *out = instance;
    return GPU_TEST_PASS;
}

/* Whether a device can be made of the adapter. The list has adapters that
 * creation refuses (GPU-023): NOT_SUPPORTED skips one, and an error logged with
 * it still fails the verdict. Any other result fails. */
static inline int gpu_test_probe(GpuAdapter *adapter, bool *out_usable) {
    GpuDevice *device = NULL;
    const EngineResult result = gpu_device_create(&device, adapter, engine_default_allocator());
    gpu_device_destroy(device);
    *out_usable = result == ENGINE_RESULT_SUCCESS;
    CHECK(*out_usable || result == ENGINE_RESULT_NOT_SUPPORTED, "gpu_device_create returned %s",
          engine_result_name(result));
    return 0;
}

/* After every object is destroyed: the errors logged over the whole run. */
static inline int gpu_test_verdict(const GpuTestLog *log, int status) {
    if (log->errors != 0) {
        fprintf(stderr, "✗ FAIL: %u errors were logged\n", (unsigned)log->errors);
        return GPU_TEST_FAIL;
    }
    return status;
}

#endif
