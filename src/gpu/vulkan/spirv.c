/* The SPIR-V scan of GPU-102. Layout and values:
 * https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html
 * https://github.com/KhronosGroup/SPIRV-Headers/blob/vulkan-sdk-1.4.370.0/include/spirv/unified1/spirv.h
 * Spelled here: the headers are not a part of every Vulkan installation. */

#include <string.h>

#include "src/gpu/vulkan/spirv.h"

#define HEADER_WORDS 5u
#define MAGIC        0x07230203u
#define VERSION_1_0  0x00010000u
#define VERSION_1_6  0x00010600u /* the highest Vulkan 1.3 must accept */

enum {
    OP_EXTENSION = 10,
    OP_ENTRY_POINT = 15,
    OP_CAPABILITY = 17,
    OP_FUNCTION = 54,
    OP_FUNCTION_END = 56,
    OP_VARIABLE = 59,
};
enum { MODEL_VERTEX = 0, MODEL_FRAGMENT = 4 };
enum { CAPABILITY_MATRIX = 0, CAPABILITY_SHADER = 1 };
enum { STORAGE_INPUT = 1, STORAGE_OUTPUT = 3, STORAGE_PRIVATE = 6, STORAGE_FUNCTION = 7 };

static uint32_t word_at(const uint8_t *code, size_t index) {
    uint32_t word;
    memcpy(&word, code + index * 4, sizeof word); /* the bytes need no alignment */
    return word;
}

/* What the walk has found so far. */
typedef struct {
    uint32_t entry_points, entry_id;
    size_t entry_at;         /* its first word */
    uint32_t entry_words;
    bool entry_defined, in_function, unsupported;
} Scan;

/* The fewest words of an instruction whose fields are read. */
static uint32_t min_words(uint32_t opcode) {
    switch (opcode) {
    case OP_CAPABILITY: return 2;
    case OP_ENTRY_POINT: return 4; /* model, function, at least one word of name */
    case OP_VARIABLE: return 4;    /* type, result, storage class */
    case OP_FUNCTION: return 5;
    default: return 1;
    }
}

/* False: malformed. */
static bool instruction(Scan *scan, const uint8_t *code, size_t at, uint32_t opcode, uint32_t words) {
    switch (opcode) {
    case OP_CAPABILITY: {
        const uint32_t capability = word_at(code, at + 1);
        scan->unsupported |= capability != CAPABILITY_MATRIX && capability != CAPABILITY_SHADER;
        break;
    }
    case OP_EXTENSION:
        scan->unsupported = true;
        break;
    case OP_ENTRY_POINT:
        scan->entry_points++;
        scan->entry_at = at;
        scan->entry_words = words;
        scan->entry_id = word_at(code, at + 2);
        break;
    case OP_VARIABLE: {
        const uint32_t storage = word_at(code, at + 3);
        scan->unsupported |= storage != STORAGE_INPUT && storage != STORAGE_OUTPUT && storage != STORAGE_PRIVATE &&
                             storage != STORAGE_FUNCTION;
        break;
    }
    case OP_FUNCTION:
        if (scan->in_function) {
            return false;
        }
        scan->in_function = true;
        /* Functions come after the entry points. */
        scan->entry_defined |= scan->entry_points != 0 && word_at(code, at + 2) == scan->entry_id;
        break;
    case OP_FUNCTION_END:
        scan->in_function = false;
        break;
    default:
        break;
    }
    return true;
}

/* The bytes of the name, its terminator included; 0: not terminated inside the
 * instruction. A literal string fills each word from its low byte up. */
static size_t name_size(const uint8_t *code, size_t first_word, size_t end_word) {
    for (size_t i = first_word; i < end_word; i++) {
        const uint32_t word = word_at(code, i);
        for (uint32_t byte = 0; byte < 4; byte++) {
            if (((word >> (byte * 8)) & 0xffu) == 0) {
                return (i - first_word) * 4 + byte + 1;
            }
        }
    }
    return 0;
}

EngineResult gpu_vk_spirv_check(const uint8_t *code, size_t size, int32_t stage, GpuVkEntryPoint *out) {
    const size_t count = size / 4;
    if (size % 4 != 0 || count < HEADER_WORDS || word_at(code, 0) != MAGIC) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const uint32_t version = word_at(code, 1);
    Scan scan = {.unsupported = version < VERSION_1_0 || version > VERSION_1_6 || (version & 0xff0000ffu) != 0};

    for (size_t at = HEADER_WORDS; at < count;) {
        const uint32_t first = word_at(code, at);
        const uint32_t words = first >> 16, opcode = first & 0xffffu;
        if (words < min_words(opcode) || words > count - at || !instruction(&scan, code, at, opcode, words)) {
            return ENGINE_RESULT_INVALID_ARGUMENT;
        }
        at += words;
    }
    const uint32_t model = stage == GPU_SHADER_STAGE_VERTEX ? MODEL_VERTEX : MODEL_FRAGMENT;
    if (scan.entry_points != 1 || word_at(code, scan.entry_at + 1) != model || !scan.entry_defined ||
        scan.in_function) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    const size_t length = name_size(code, scan.entry_at + 3, scan.entry_at + scan.entry_words);
    if (length == 0) {
        return ENGINE_RESULT_INVALID_ARGUMENT;
    }
    if (scan.unsupported) {
        return ENGINE_RESULT_NOT_SUPPORTED;
    }
    *out = (GpuVkEntryPoint){(scan.entry_at + 3) * 4, length};
    return ENGINE_RESULT_SUCCESS;
}
