/* Self-containment check for src/gpu/api.h: this file includes api.h and
 * nothing else, so a missing include in api.h fails the build. CMake compiles it
 * as C17 and as C23 (tests/gpu/CMakeLists.txt). */

#include "src/gpu/api.h"

int main(void) {
    return 0;
}
