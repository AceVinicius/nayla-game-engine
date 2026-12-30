/* Architecture invariants, checked by grep independently of the build-time
 * checks in cmake/Common.cmake, so a regression there (quoting, a dropped
 * command) cannot silently leave an invariant untested.
 *
 * Each row is a shell command that prints matches and exits 0 when it finds
 * a VIOLATION. A row passes when the command finds nothing, so TOOLS_CONTROL
 * first proves that commands can run at all. */

#include <stdio.h>
#include <stdlib.h>
#include "src/core/engine.h"

#if !defined(NAYLA_CORE_SRC_DIR) || !defined(NAYLA_RENDERER_SRC_DIR) || !defined(NAYLA_REPO_ROOT) || \
    !defined(NAYLA_PLATFORM_SRC_DIR) || !defined(NAYLA_GPU_SRC_DIR) || !defined(NAYLA_FORBIDDEN_INCLUDES) || \
    !defined(NAYLA_FORBIDDEN_GPU_SDK_INCLUDES) || !defined(NAYLA_PLATFORM_SDK_INCLUDES) || \
    !defined(NAYLA_PLATFORM_SDK_IMPORTS) || !defined(NAYLA_C_SCAN)
# error "NAYLA_*_DIR / NAYLA_REPO_ROOT / NAYLA_*_INCLUDES / NAYLA_*_IMPORTS / NAYLA_C_SCAN must be defined by CMake (tests/architecture/CMakeLists.txt)"
#endif

#define Q(path) "'" path "'"
#define CORE Q(NAYLA_CORE_SRC_DIR)
#define REND Q(NAYLA_RENDERER_SRC_DIR)
#define BOTH CORE " " REND
#define GPU Q(NAYLA_GPU_SRC_DIR)
#define ENGINE_DIRS BOTH " " GPU
#define API_H Q(NAYLA_PLATFORM_SRC_DIR "/api.h")
#define NATIVE_H Q(NAYLA_PLATFORM_SRC_DIR "/native.h")
#define GPU_API_H Q(NAYLA_GPU_SRC_DIR "/api.h")
#define PLAT_DIR Q(NAYLA_PLATFORM_SRC_DIR)
#define PLAT_OS_DIR(os) Q(NAYLA_PLATFORM_SRC_DIR "/" os)
#define PLAT_OS_DIRS PLAT_OS_DIR("win32") " " PLAT_OS_DIR("macos") " " PLAT_OS_DIR("linux")

/* The shared PLAT-INV-3(b) list, the same file cmake/Common.cmake reads.
 * grep -i: the match is case-insensitive. */
#define FORBIDDEN_LIST Q(NAYLA_FORBIDDEN_INCLUDES)
#define GPU_SDK_LIST Q(NAYLA_FORBIDDEN_GPU_SDK_INCLUDES)
#define NO_FORBIDDEN(where, paths) \
    {"PLAT-INV-3(b): no forbidden includes in " where, \
     "grep -rniE -f " FORBIDDEN_LIST " " paths}
#define NO_GPU_SDK(where, paths) \
    {"PLAT-INV-3(b): no GPU SDK includes in " where, \
     "grep -rniE -f " GPU_SDK_LIST " " paths}
/* A grep error (missing file, invalid regex) exits 2, and a row counts exit 0
 * as a violation, so an error would pass silently. This row fails when the
 * list is empty or missing, or when grep cannot compile it (exit 2). */
#define LIST_GUARD(name, list) \
    {"guard: " name " list is present and compiles", \
     "test ! -s " list " || { grep -E -f " list " /dev/null; test $? -eq 2; }"}
/* A broken inline pattern makes grep exit 2, which its row counts as a pass. */
#define PATTERN_GUARD(name, patterns) \
    {"guard: " name " pattern compiles", "grep -E " patterns " /dev/null; test $? -eq 2"}
/* PLAT-INV-14 patterns, shared by the rows and their guard.
 * VAR: a column-0 declaration, with an optional array suffix, ending in ";" or ",".
 * FP: a column-0 function-pointer declarator "(*name"; the line must start
 * with a type token, so a statement such as "(*cb)(x);" or an indented
 * "return (*cb)(x);" inside a function body never matches. */
#define PLAT14_VAR "^[A-Za-z_][A-Za-z0-9_ *]*[ *][*]?[A-Za-z_][A-Za-z0-9_]*(\\[[^]]*\\])*[[:space:]]*(=[^;]*)?[;,]"
#define PLAT14_FP "^[A-Za-z_][A-Za-z0-9_ *]*\\([[:space:]]*\\*[[:space:]]*(const[[:space:]]+)?[A-Za-z_]"

/* File-scope state (CLAUDE.md invariant #5): a column-0 non-const variable.
 * See the PLAT-INV-14 rows for what the pipeline exempts. */
#define NO_FILE_STATE(label, dir) \
    {label, \
     "grep -rnE --include='*.c' --include='*.m' --include='*.h'" \
     " -e '" PLAT14_VAR "' -e '" PLAT14_FP "' " dir \
     " | sed -E 's/\"[^\"]*\"//g; s/[{][^{}]*[}]//g; s/=[^,;]*//g; s/[)][[:space:]]*[(][^()]*[)]/)/g'" \
     " | grep -vE ':[0-9]+:[^*,]*\\bconst\\b[^*,]*$|:[0-9]+:[^,]*\\*[[:space:]]*const\\b[^*,]*$" \
     "|:[0-9]+:.*\\btypedef\\b|:[0-9]+:(struct|union|enum)[[:space:]]+[A-Za-z_0-9]+[[:space:]]*;'"}

#define ALLOC_CALLS "\\b(malloc|calloc|realloc|aligned_alloc|free)\\s*\\("
#define ALLOC_STATE "\\bstatic\\b[^(]*Allocator"
#define LOG_STATE "\\bstatic\\b[^(]*(EngineLogger|EngineLogSink|EngineLogLevel)"
/* The rows on the two patterns above exempt any line with "const", so a mutable
 * pointer to const passes them. This one matches such a declarator: after its
 * last "*" comes the name, not "const", then the end of the declarator or of the
 * line (a wrapped initializer). A function's name is followed by "(". */
#define MUTABLE_PTR(types) "\\bstatic\\b[^(=;]*(" types ")[A-Za-z0-9_ *]*" \
    "\\*[[:space:]]*((volatile|restrict)[[:space:]]+)?[A-Za-z_][A-Za-z0-9_]*(\\[[^]]*\\])*" \
    "[[:space:]]*([=;,/]|$|__attribute__)"
#define ALLOC_PTR MUTABLE_PTR("Allocator")
#define LOG_PTR MUTABLE_PTR("EngineLogger|EngineLogSink|EngineLogLevel")
/* "*const" at the end of a line has its name on the next one. */
#define PTR_HITS(pat) " | grep -E '" pat "' | grep -vE '\\*[[:space:]]*const[[:space:]]*$'"
/* Proves the pattern on samples of one type: each flagged line is reported,
 * none of the others is. */
#define PTR_GUARDS(pat, type) \
    {"guard: mutable pointer to " type " is flagged", \
     "test \"$(printf '%s\\n' 'static const " type " *saved =' 'static const " type " *saved;'" \
     " 'static " type " const *saved = 0;' 'static const " type " *const *saved;'" \
     " '    static const " type "* saved[2] = {0};'" PTR_HITS(pat) " | grep -c .)\" -ne 5"}, \
    {"guard: const " type " declarations and functions are not flagged", \
     "printf '%s\\n' 'static const " type " object = {' 'static const " type " *const saved = 0;'" \
     " 'static const " type " *const' 'static const " type " *get(void) {'" \
     " 'static void use(const " type " *a);' ' * returns a static const " type "'" PTR_HITS(pat)}
/* grep -v matches the file path prefix of each "path:line:text" hit. */
#define NOT_IN(file) " | grep -v " file

/* LOG-INV-9: one row per name so a failure names which one fired. */
#define NO_STREAM(name, pat) \
    PATTERN_GUARD("LOG-INV-9 " name, "-e '" pat "'"), \
    {"LOG-INV-9: no " name " in core, renderer or gpu", \
     "grep -rE '" pat "' " ENGINE_DIRS NOT_IN("/log_console.c:")}

/* Comment, literal and line-continuation aware rows (c_scan.awk). A find or
 * awk error (e.g. a missing path) counts as a violation. */
#define SCAN_AWK(mode) "awk -v mode=" mode " -f " Q(NAYLA_C_SCAN)
#define SCAN(mode, paths) \
    "out=$(find " paths " -type f \\( -name '*.[chm]' -o -name '*.inc' \\) -exec " \
    SCAN_AWK(mode) " {} +) || exit 0; test -n \"$out\" && printf '%s\\n' \"$out\""
/* Proves the scan on samples; each argument of printf is one source line. */
#define SCAN_HITS(form, mode, lines) \
    {"guard: scan catches " form, \
     "test -z \"$(printf '%s\\n' " lines " | " SCAN_AWK(mode) ")\""}
#define SCAN_IGNORES(form, mode, lines) \
    {"guard: scan ignores " form, \
     "out=$(printf '%s\\n' " lines " | " SCAN_AWK(mode) ") || exit 0; test -n \"$out\""}

/* Must SUCCEED: a shell or tool that does not work fails every row's command,
 * which would pass every row. */
#define TOOLS_CONTROL \
    "printf 'a\\n' | grep -q a" \
    " && test \"$(printf 'a\\n' | awk '{ print $1 }')\" = a" \
    " && test \"$(printf 'a\\n' | sed 's/a/b/')\" = b" \
    " && test -n \"$(find " CORE " -name engine.c)\""

/* Runs `cmd` in a POSIX shell and returns 0 only if it succeeded; -1 means it
 * could not be started. */
#if defined(_WIN32)
/* system() uses cmd.exe. The command goes to bash on stdin, so cmd.exe never
 * parses it; the outer quotes are the pair cmd.exe strips. */
static int run_shell(const char *cmd) {
    FILE *shell = _popen("\"\"" NAYLA_BASH "\" -s\"", "wb");
    if (shell == NULL) {
        return -1;
    }
    fputs(cmd, shell);
    return _pclose(shell);
}
#else
static int run_shell(const char *cmd) {
    return system(cmd);
}
#endif

typedef struct {
    const char *label;
    const char *violation_cmd;
} Check;

static const Check checks[] = {
    LIST_GUARD("forbidden-includes", FORBIDDEN_LIST),
    LIST_GUARD("GPU SDK", GPU_SDK_LIST),
    NO_FORBIDDEN("core and renderer", BOTH),
    NO_FORBIDDEN("platform api.h", API_H),
    NO_FORBIDDEN("platform native.h", NATIVE_H),
    NO_FORBIDDEN("gpu api.h", GPU_API_H),
    NO_GPU_SDK("core and renderer", BOTH),
    NO_GPU_SDK("gpu api.h", GPU_API_H),
    /* Every file of src/gpu, shared headers included, which no build-time check
     * scans. Only surface files may include OS headers (ADR-010). */
    {"PLAT-INV-3(b): no forbidden includes in src/gpu outside surface files",
     "grep -rniE -f " FORBIDDEN_LIST " " GPU
     " | grep -vE '/surface_(win32|cocoa|x11|wayland)\\.(c|m):'"},
    /* The rows over src/gpu would pass on a missing path (grep exit 2). */
    {"guard: src/gpu and src/gpu/api.h exist", "test ! -d " GPU " || test ! -f " GPU_API_H},
    /* Every conditional form, not only #ifdef. */
    SCAN_HITS("#if on a GPU backend", "gpu", "'#if defined(VULKAN)'"),
    SCAN_HITS("a continued #if", "gpu", "'#if defined(FOO) || \\' 'defined(VULKAN)'"),
    SCAN_HITS("a continued #ifdef", "gpu", "'#ifdef \\' 'METAL'"),
    SCAN_HITS("a comment inside a directive", "gpu", "'# /* a' 'b */ elifndef D3D12'"),
    SCAN_IGNORES("comments and code naming GPU backends", "gpu",
                 "'// #if VULKAN' '/*' '#ifdef METAL' '*/' '#if FOO /* not Vulkan */' 'int metal;'"),
    {"no GPU SDK branching (#if on Vulkan, D3D12 or Metal) in core and renderer", SCAN("gpu", BOTH)},

    /* ADR-013 Decision 5: CI never declares a missing GPU. */
    {"guard: ci.yml and tools/ exist",
     "test ! -f " Q(NAYLA_REPO_ROOT "/.github/workflows/ci.yml") " || test ! -d " Q(NAYLA_REPO_ROOT "/tools")},
    {"ADR-013: no NAYLA_TEST_NO_GPU in the workflows or tools/",
     "grep -rn 'NAYLA_TEST_NO_GPU' " Q(NAYLA_REPO_ROOT "/.github") " " Q(NAYLA_REPO_ROOT "/tools")},

    /* PLAT-INV-3(c): the same lists forbid_platform_os_sdk reads at build time,
     * over every OS backend directory whichever backend is selected. A missing
     * directory makes grep exit 2, which counts as a pass, so it is guarded. */
    LIST_GUARD("platform SDK includes", Q(NAYLA_PLATFORM_SDK_INCLUDES)),
    LIST_GUARD("platform SDK imports", Q(NAYLA_PLATFORM_SDK_IMPORTS)),
    {"guard: PLAT-INV-3(c) backend directories exist (win32, macos, linux)",
     "for d in " PLAT_OS_DIRS "; do test -d \"$d\" || exit 0; done; exit 1"},
    {"PLAT-INV-3(c): no GPU SDK include in platform OS backends",
     "grep -rniE -f " Q(NAYLA_PLATFORM_SDK_INCLUDES) " " PLAT_OS_DIRS},
    {"PLAT-INV-3(c): no GPU or presentation @import in platform OS backends",
     "grep -rniE -f " Q(NAYLA_PLATFORM_SDK_IMPORTS) " " PLAT_OS_DIRS},

    PATTERN_GUARD("ALLOC-INV-7", "-e '" ALLOC_CALLS "'"),
    {"ALLOC-INV-7: no direct allocation in core outside allocator.c",
     "grep -rE '" ALLOC_CALLS "' " CORE NOT_IN("allocator.c")},
    {"ALLOC-INV-7: no direct allocation in renderer",
     "grep -rE '" ALLOC_CALLS "' " REND},
    {"ALLOC-INV-7: no direct allocation in gpu",
     "grep -rE '" ALLOC_CALLS "' " GPU},
    {"ALLOC-INV-8: allocator.h avoids uintptr_t and EngineResult",
     "grep -E 'uintptr_t|EngineResult' '" NAYLA_CORE_SRC_DIR "/allocator.h'"},
    {"ALLOC-INV-8: allocator.h includes only <stddef.h>",
     "grep '#include' '" NAYLA_CORE_SRC_DIR "/allocator.h'" NOT_IN("stddef.h")},
    {"ALLOC-INV-9: no surviving allocator function-pointer names",
     "grep -rE 'engine_alloc_fn|engine_free_fn|engine_set_allocators' " BOTH},
    /* \bstatic\b does not match static_assert; `grep -v const` allows the
     * sanctioned static const singletons. Matched on "Allocator" because
     * every allocator type name contains it. [^(]* requires the type to come
     * before any "(", so static helper functions taking the type as a
     * parameter are not mistaken for mutable globals. */
    PATTERN_GUARD("ALLOC-INV-10", "-e '" ALLOC_STATE "'"),
    {"ALLOC-INV-10: no file-scope mutable allocator state",
     "grep -rE '" ALLOC_STATE "' " ENGINE_DIRS NOT_IN("const")},
    PATTERN_GUARD("ALLOC-INV-10 pointer", "-e '" ALLOC_PTR "'"),
    PTR_GUARDS(ALLOC_PTR, "EngineAllocator"),
    {"ALLOC-INV-10: no mutable static pointer to an allocator",
     "grep -rh static " ENGINE_DIRS PTR_HITS(ALLOC_PTR)},

    NO_STREAM("printf", "\\bprintf\\s*\\("),
    NO_STREAM("fprintf", "\\bfprintf\\s*\\("),
    NO_STREAM("puts", "\\bputs\\s*\\("),
    NO_STREAM("fputs", "\\bfputs\\s*\\("),
    NO_STREAM("fwrite", "\\bfwrite\\s*\\("),
    NO_STREAM("stdout", "\\bstdout\\b"),
    NO_STREAM("stderr", "\\bstderr\\b"),

    /* Unbounded string writes, banned in all engine code. */
    SCAN_HITS("a plain banned call", "calls", "'strcpy(d, s);'"),
    SCAN_HITS("a parenthesized name", "calls", "'(strcat)(d, s);'"),
    SCAN_HITS("a comment before (", "calls", "'sprintf /* copy */ (d, s);'"),
    SCAN_HITS("a newline before (", "calls", "'gets' '(d);'"),
    SCAN_HITS("a spliced name", "calls", "'str\\' 'cpy(d, s);'"),
    SCAN_HITS("a call after literals and comments", "calls",
              "'int n = 1'\\''000; f(\"//\"); strcpy(d, s);'"),
    SCAN_IGNORES("comments, strings and longer names", "calls",
                 "'// strcpy(d, s)' '/* gets' '(x) */' 'f(\"sprintf(\");' 'fgets(b, n, f); snprintf(b, n, f);'"),
    {"security: no strcpy, strcat, sprintf or gets in src/ or main.c",
     SCAN("calls", Q(NAYLA_REPO_ROOT "/src") " " Q(NAYLA_REPO_ROOT "/main.c"))},

    {"RESULT-INV-4: public headers return EngineResult, not bare int32_t",
     "grep -E '^int32_t [a-z_]*_(init|shutdown|create|destroy)' '" NAYLA_CORE_SRC_DIR "/engine.h' '"
     NAYLA_RENDERER_SRC_DIR "/api.h'"},
    {"RESULT-INV-5: no result type other than EngineResult",
     "grep -rE 'typedef.*Result|engine_error_t' " BOTH NOT_IN("'typedef enum EngineResult'")},
    {"RESULT-INV-6: no bare return -1 / return 1",
     "grep -rE 'return\\s+-?1\\s*;' " BOTH NOT_IN("allocator.c")},
    {"RESULT-INV-9: no global error state",
     "grep -rE '_last_error|_get_error' " BOTH},

    PATTERN_GUARD("LOG-INV-5", "-e '" LOG_STATE "'"),
    {"LOG-INV-5: no file-scope mutable logger state",
     "grep -rE '" LOG_STATE "' " ENGINE_DIRS NOT_IN("const")},
    PATTERN_GUARD("LOG-INV-5 pointer", "-e '" LOG_PTR "'"),
    PTR_GUARDS(LOG_PTR, "EngineLogger"),
    PTR_GUARDS(LOG_PTR, "EngineLogSink"),
    PTR_GUARDS(LOG_PTR, "EngineLogLevel"),
    {"LOG-INV-5: no mutable static pointer to a logger type",
     "grep -rh static " ENGINE_DIRS PTR_HITS(LOG_PTR)},
    /* Repo-wide, but C sources only: docs and tasks discuss these names in
     * prose, and this file names them to check for them. */
    {"LOG-INV-5: no global logger symbols anywhere in C source",
     "grep -rE --include='*.c' --include='*.h' --exclude='test_core_invariants.c' "
     "--exclude-dir='cmake-build-*' --exclude-dir='.git' "
     "'default_logger|global_log|log_set_global' " Q(NAYLA_REPO_ROOT)},
    {"LOG-INV-10: logging.h includes exactly five headers",
     "test \"$(grep -cE '^#[[:space:]]*include' '" NAYLA_CORE_SRC_DIR "/logging.h')\" -ne 5"},
    {"LOG-INV-10: logging.h avoids allocator.h, stdio.h, malloc, _Atomic",
     "grep -E 'allocator\\.h|<stdio\\.h>|malloc|_Atomic' '" NAYLA_CORE_SRC_DIR "/logging.h'"},

    /* PLAT-INV-2: native handles stay in platform/GPU backends and tests/platform/.
     * This file names them to check for them, so it is excluded. */
    {"PLAT-INV-2: no native-handle names outside backends and tests/platform",
     "grep -rE 'platform/native\\.h|PlatformNative(Window|Object)|platform_window_get_native' "
     CORE " " REND " " API_H " " Q(NAYLA_GPU_SRC_DIR "/api.h") " " Q(NAYLA_REPO_ROOT "/tests")
     " | grep -v '/tests/platform/' | grep -v '/test_core_invariants.c:'"},

    /* PLAT-INV-3(a): exact include sets (PLATFORM-094), sorted so order does not matter.
     * Spaces are stripped so "#include <x>" and "#include<x>" compare equal. */
    {"PLAT-INV-3(a): api.h includes exactly PLATFORM-094's set",
     "test \"$(grep -E '^#[[:space:]]*include' " API_H " | sed 's/[[:space:]]//g' | sort)\""
     " != \"$(printf '%s\\n' '#include<stdbool.h>' '#include<stddef.h>' '#include<stdint.h>'"
     " '#include\"src/core/result.h\"' '#include\"src/core/allocator.h\"'"
     " '#include\"src/core/logging.h\"' | sort)\""},
    {"PLAT-INV-3(a): native.h includes exactly PLATFORM-094's set",
     "test \"$(grep -E '^#[[:space:]]*include' " NATIVE_H " | sed 's/[[:space:]]//g' | sort)\""
     " != \"$(printf '%s\\n' '#include<stdint.h>' '#include\"src/platform/api.h\"' | sort)\""},
    {"PLAT-INV-3(a): platform headers have no void * outside user_data",
     "grep -nE 'void[[:space:]]*\\*' " API_H " " NATIVE_H " | grep -v user_data"},
    {"PLAT-INV-3(a): platform headers have no bool struct field",
     "grep -nE '^[[:space:]]+bool[[:space:]]' " API_H " " NATIVE_H},
    {"PLAT-INV-3(a): platform headers have no u32-style shorthand",
     "grep -nwE 'u(8|16|32|64)' " API_H " " NATIVE_H},
    {"PLAT-INV-3(a): platform headers have no _t-suffixed engine type",
     "grep -howE '[A-Za-z_][A-Za-z0-9_]*_t' " API_H " " NATIVE_H
     " | grep -vE '^(u?int(8|16|32|64)|size|ptrdiff|max_align|intptr|uintptr)_t$'"},

    /* PLAT-INV-5: the only Platform API declarations without a Platform or
     * PlatformWindow pointer parameter are the four stateless functions.
     * Column-0 lines are declarations, pointer-returning ones included; sed
     * drops everything up to the "(" so only the parameter list is checked.
     * A multi-line declaration keeps its first parameter on its first line. */
    {"PLAT-INV-5: only the four stateless functions lack a Platform pointer",
     "grep -E '^[A-Za-z_][A-Za-z0-9_ *]*[[:space:]*]platform_[a-z0-9_]+\\(' " API_H
     " | grep -vE 'platform_(time_now_ns|thread_current_id|log_time_source|log_thread_id_source)\\('"
     " | sed 's/^[^(]*(//' | grep -E -v 'Platform(Window)?[[:space:]]*\\*'"},

    /* PLAT-INV-14: a file-scope variable is a column-0 declaration with no "("
     * before the name, ending in ";" or ",", and a function-pointer variable is
     * a column-0 "(*name". .c, .m and .h are scanned: a backend-private header
     * can carry state into every file that includes it. The second grep drops
     * const and typedef lines (static const is allowed) and bare struct/union/
     * enum forward declarations. Heuristic: an indented or multi-line file-scope
     * declaration is not seen. */
    PATTERN_GUARD("PLAT-INV-14", "-e '" PLAT14_VAR "' -e '" PLAT14_FP "'"),
    /* sed first removes what cannot qualify a declarator: string literals,
     * {...} initializers, each "= value", and a function pointer's parameter
     * list. What remains is checked as ONE declarator: a line still holding a
     * "," declares several and is never exempt, so each declarator's constness
     * counts on its own. A declarator is const when it has no "*" and a
     * "const", or when "*const" follows its last "*" (the pointer itself);
     * "static const char *p" keeps its pointer mutable, so it is flagged. */
    NO_FILE_STATE("PLAT-INV-14: no file-scope non-const variable under src/platform (.c, .m, .h)", PLAT_DIR),
    NO_FILE_STATE("no file-scope non-const variable under src/gpu (.c, .m, .h)", GPU),
};

int main(void) {
    int failures = 0;

    /* Lifecycle: the public API returns EngineResult end to end. */
    Engine *e = NULL;
    if (engine_init(&e, NULL, NULL) != ENGINE_RESULT_SUCCESS ||
        engine_tick(e) != ENGINE_RESULT_SUCCESS ||
        engine_shutdown(e) != ENGINE_RESULT_SUCCESS) {
        fprintf(stderr, "✗ engine_init/tick/shutdown lifecycle failed\n");
        failures++;
    } else {
        printf("✓ engine_init/tick/shutdown lifecycle\n");
    }

    if (run_shell(TOOLS_CONTROL) != 0) {
        fprintf(stderr, "✗ control: the shell, grep, awk, sed or find does not work\n");
        return 1;
    }

    for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        fflush(stdout); /* the shell writes to the same stream */
        int status = run_shell(checks[i].violation_cmd);
        if (status == 0 || status == -1) {
            fprintf(stderr, "✗ %s\n", checks[i].label);
            failures++;
        } else {
            printf("✓ %s\n", checks[i].label);
        }
    }

    if (failures != 0) {
        fprintf(stderr, "\n%d architecture invariant(s) violated\n", failures);
        return 1;
    }
    printf("\n✅ All architecture invariants verified!\n");
    return 0;
}
