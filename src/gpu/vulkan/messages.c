#include "src/gpu/vulkan/messages.h"

#include <string.h>

static void lock(GpuVkMessages *messages) {
    while (atomic_flag_test_and_set_explicit(&messages->lock, memory_order_acquire)) {
    }
}

static void unlock(GpuVkMessages *messages) {
    atomic_flag_clear_explicit(&messages->lock, memory_order_release);
}

void gpu_vk_messages_init(GpuVkMessages *messages) {
    memset(messages, 0, sizeof *messages);
    atomic_flag_clear(&messages->lock);
}

void gpu_vk_messages_push(GpuVkMessages *messages, EngineLogLevel level, const char *text) {
    if (!text) {
        text = "(no message)";
    }
    lock(messages);
    if (messages->count == GPU_VK_MESSAGE_CAPACITY) {
        uint32_t *dropped = level >= ENGINE_LOG_LEVEL_ERROR ? &messages->dropped_errors : &messages->dropped_warnings;
        if (*dropped < UINT32_MAX) {
            ++*dropped;
        }
    } else {
        const uint32_t index = (messages->first + messages->count) % GPU_VK_MESSAGE_CAPACITY;
        size_t length = 0;
        while (length < GPU_VK_MESSAGE_SIZE - 1 && text[length] != '\0') {
            length++;
        }
        memcpy(messages->entries[index].text, text, length);
        messages->entries[index].text[length] = '\0';
        messages->entries[index].level = (int32_t)level;
        messages->count++;
    }
    unlock(messages);
}

void gpu_vk_messages_flush(GpuVkMessages *messages, const EngineLogger *logger) {
    char text[GPU_VK_MESSAGE_SIZE];
    for (;;) {
        lock(messages);
        if (messages->count == 0) {
            break;
        }
        const int32_t level = messages->entries[messages->first].level;
        memcpy(text, messages->entries[messages->first].text, sizeof text);
        messages->first = (messages->first + 1) % GPU_VK_MESSAGE_CAPACITY;
        messages->count--;
        /* The sink runs without the lock. */
        unlock(messages);
        if (level >= ENGINE_LOG_LEVEL_ERROR) {
            ENGINE_LOG_ERROR(logger, "Gpu", "%s", text);
        } else {
            ENGINE_LOG_WARN(logger, "Gpu", "%s", text);
        }
    }
    const uint32_t errors = messages->dropped_errors;
    const uint32_t warnings = messages->dropped_warnings;
    messages->dropped_errors = 0;
    messages->dropped_warnings = 0;
    unlock(messages);
    if (errors) {
        ENGINE_LOG_ERROR(logger, "Gpu", "%u driver errors were dropped: the queue was full", (unsigned)errors);
    }
    if (warnings) {
        ENGINE_LOG_WARN(logger, "Gpu", "%u driver warnings were dropped: the queue was full", (unsigned)warnings);
    }
    (void)logger; /* the log macros compile away at high ENGINE_LOG_COMPILE_MIN_LEVEL */
}
