/* Driver messages wait here until a GPU API call logs them: the backend calls
 * the logger only on the platform thread, inside a call (GPU-012), and a driver
 * may report from any thread. Internal to the Vulkan backend. */
#ifndef NAYLA_GPU_VULKAN_MESSAGES_H
#define NAYLA_GPU_VULKAN_MESSAGES_H

#include <stdatomic.h>
#include <stdint.h>

#include "src/core/logging.h"

#define GPU_VK_MESSAGE_CAPACITY 16u
_Static_assert(GPU_VK_MESSAGE_CAPACITY >= 16u, "GPU-022: room for at least 16 messages");
#define GPU_VK_MESSAGE_SIZE     1024u

typedef struct {
    atomic_flag lock;
    uint32_t first, count;
    uint32_t dropped_errors, dropped_warnings;
    struct {
        int32_t level; /* an EngineLogLevel */
        char text[GPU_VK_MESSAGE_SIZE];
    } entries[GPU_VK_MESSAGE_CAPACITY];
} GpuVkMessages;

void gpu_vk_messages_init(GpuVkMessages *messages);

/* Any thread. Copies the text, cut to fit; a full queue counts the loss. */
void gpu_vk_messages_push(GpuVkMessages *messages, EngineLogLevel level, const char *text);

/* The platform thread. Logs and removes what is queued, oldest first. */
void gpu_vk_messages_flush(GpuVkMessages *messages, const EngineLogger *logger);

#endif
