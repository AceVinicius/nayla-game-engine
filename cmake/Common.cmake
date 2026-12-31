# Common CMake utilities for the game engine.
#
# The forbid_* checks are grep-based and run before the target builds. They
# delegate to cmake/forbid-pattern.sh instead of an inline `bash -c "..."`
# one-liner, which the generator's shell quoting mangles. Patterns reach the
# script in a file, never as arguments: on Windows, Git's bash globs an unquoted
# argument from MSBuild and eats its backslashes (`\(` arrives as `(`).
#
# Patterns are extended regexes (grep -E). Include checks are case-insensitive;
# the allocation and output checks stay case-sensitive, as before.
include(CheckCCompilerFlag)
include(CheckCSourceCompiles)
include(CheckLinkerFlag)
include(CheckPIESupported)

set(NAYLA_FORBID_PATTERN_SCRIPT "${CMAKE_SOURCE_DIR}/cmake/forbid-pattern.sh")

# The shell of the forbid_* checks and the shell-based tests. On Windows it is
# Git's: a bare `bash` can be the WSL launcher in System32.
if(CMAKE_HOST_WIN32)
  find_package(Git REQUIRED)
  cmake_path(GET GIT_EXECUTABLE PARENT_PATH _nayla_git_dir)
  find_program(NAYLA_BASH bash REQUIRED NO_DEFAULT_PATH
    HINTS "${_nayla_git_dir}/../bin" "${_nayla_git_dir}/../../bin")
else()
  find_program(NAYLA_BASH bash REQUIRED)
endif()

# The hardening this toolchain supports. Sets in the caller:
# NAYLA_HARDENING_COMPILE and NAYLA_HARDENING_LINK (options),
# NAYLA_HARDENING_FORTIFY (a $<CONFIG> condition) and
# NAYLA_HARDENING_FORTIFY_LEVEL. tests/architecture reads it too, so that the
# test expects what the helper decided.
# GCC, Clang and AppleClang follow the OpenSSF guide, each option only where a
# probe accepts it (compiler, linker, architecture):
# https://best.openssf.org/Compiler-Hardening-Guides/Compiler-Options-Hardening-Guide-for-C-and-C++.html
# _FORTIFY_SOURCE needs optimization and conflicts with sanitizers, so only the
# optimized configurations without -fsanitize get it. Level 3 needs GCC 12 with
# glibc, which otherwise warns and uses 2:
# https://github.com/bminor/glibc/blob/glibc-2.35/include/features.h
# MSVC:
# https://learn.microsoft.com/en-us/cpp/build/reference/sdl-enable-additional-security-checks
# https://learn.microsoft.com/en-us/cpp/build/reference/guard-enable-control-flow-guard
# https://learn.microsoft.com/en-us/cpp/build/reference/dynamicbase
# https://learn.microsoft.com/en-us/cpp/build/reference/cetcompat (x64 only)
function(nayla_hardening_options)
  set(_compile "")
  set(_link "")
  set(_fortify "")
  set(_level 2)
  if(MSVC)
    set(_compile /sdl /guard:cf)
    set(_link /guard:cf /DYNAMICBASE)
    if(CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
      list(APPEND _link /CETCOMPAT)
    endif()
  else()
    # An ignored option must fail its probe, not warn in every compile.
    set(CMAKE_REQUIRED_FLAGS -Werror)
    foreach(_flag IN ITEMS -fstack-protector-strong -fstack-clash-protection
        -fstrict-flex-arrays=3 -fcf-protection=full -mbranch-protection=standard)
      string(MAKE_C_IDENTIFIER "NAYLA_HAS${_flag}" _has)
      check_c_compiler_flag(${_flag} ${_has})
      if(${_has})
        list(APPEND _compile ${_flag})
      endif()
    endforeach()
    # ELF only: other linkers reject -z.
    foreach(_z IN ITEMS relro now noexecstack)
      check_linker_flag(C "LINKER:-z,${_z}" NAYLA_HAS_Z_${_z})
      if(NAYLA_HAS_Z_${_z})
        list(APPEND _link "LINKER:-z,${_z}")
      endif()
    endforeach()
    # The libc header is what rejects a level.
    set(CMAKE_REQUIRED_FLAGS "-Werror -O2 -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3")
    check_c_source_compiles("#include <string.h>\nint main(void) { return 0; }" NAYLA_HAS_FORTIFY_3)
    if(NAYLA_HAS_FORTIFY_3)
      set(_level 3)
    endif()
    foreach(_config IN ITEMS Release RelWithDebInfo MinSizeRel)
      string(TOUPPER ${_config} _upper)
      if(NOT "${CMAKE_C_FLAGS} ${CMAKE_OBJC_FLAGS} ${CMAKE_C_FLAGS_${_upper}} ${CMAKE_OBJC_FLAGS_${_upper}}"
          MATCHES "-fsanitize=")
        list(APPEND _fortify ${_config})
      endif()
    endforeach()
  endif()
  # An empty $<CONFIG:> would match an empty configuration.
  if(_fortify)
    list(JOIN _fortify "," _fortify)
    set(_fortify "$<CONFIG:${_fortify}>")
  else()
    set(_fortify 0)
  endif()
  set(NAYLA_HARDENING_COMPILE "${_compile}" PARENT_SCOPE)
  set(NAYLA_HARDENING_LINK "${_link}" PARENT_SCOPE)
  set(NAYLA_HARDENING_FORTIFY "${_fortify}" PARENT_SCOPE)
  set(NAYLA_HARDENING_FORTIFY_LEVEL ${_level} PARENT_SCOPE)
endfunction()

# Applies nayla_hardening_options and PIE to `target`. Called by
# nayla_target_warnings, so every project target gets it. -U first, as a
# distribution may predefine _FORTIFY_SOURCE.
function(nayla_target_hardening target)
  check_pie_supported(LANGUAGES C)
  set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
  nayla_hardening_options()
  target_compile_options(${target} PRIVATE ${NAYLA_HARDENING_COMPILE}
    "$<${NAYLA_HARDENING_FORTIFY}:-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=${NAYLA_HARDENING_FORTIFY_LEVEL}>")
  target_link_options(${target} PRIVATE ${NAYLA_HARDENING_LINK})
endfunction()

# Warning flags for `target`, chosen per compiler by generator expression, so
# every target gets the same set, and hardens it (nayla_target_hardening).
# Usage: nayla_target_warnings(target [PEDANTIC_ERRORS])
# GCC, Clang and AppleClang: -Wall -Wextra -Wpedantic and the strict set below,
# plus -pedantic-errors with PEDANTIC_ERRORS. -Werror=format-security is an error
# even without warnings-as-errors. MSVC: /W4. Warnings-as-errors is not set here; it comes from
# CMAKE_COMPILE_WARNING_AS_ERROR. Each source language (C, Objective-C) gets its
# own branch because a $<COMPILE_LANG_AND_ID> genex matches only one language.
# MSVC has no counterpart to -pedantic-errors (C_STANDARD already selects the
# /std flag), so PEDANTIC_ERRORS adds nothing there. /utf-8: the sources are
# UTF-8, and without it MSVC reads them in the machine's code page.
function(nayla_target_warnings target)
  cmake_parse_arguments(PARSE_ARGV 1 _w "PEDANTIC_ERRORS" "" "")
  set(_gnu_flags -Wall -Wextra -Wpedantic
    -Wconversion -Wsign-conversion -Wshadow -Wstrict-prototypes -Wmissing-prototypes
    -Wformat=2 -Wvla -Wundef -Wimplicit-fallthrough -Werror=format-security)
  if(_w_PEDANTIC_ERRORS)
    list(APPEND _gnu_flags -pedantic-errors)
  endif()
  foreach(_lang IN ITEMS C OBJC)
    target_compile_options(${target} PRIVATE
      "$<$<COMPILE_LANG_AND_ID:${_lang},GNU,Clang,AppleClang>:${_gnu_flags}>"
      "$<$<COMPILE_LANG_AND_ID:${_lang},MSVC>:/W4;/utf-8>"
    )
  endforeach()
  nayla_target_hardening(${target})
endfunction()

# Reads a pattern file (one ERE per line, no comment lines) into `out` as one
# ERE joined with "|". The file is a configure dependency, so editing it re-runs
# configure. The architecture test reads the same files with `grep -f`.
function(_nayla_pattern_file_re out file)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
  file(STRINGS "${file}" _lines)
  list(JOIN _lines "|" _joined)
  set(${out} "${_joined}" PARENT_SCOPE)
endfunction()

# PLAT-INV-3(b): the forbidden-include list (OS and platform Vulkan headers).
_nayla_pattern_file_re(NAYLA_FORBIDDEN_INCLUDE_RE "${CMAKE_SOURCE_DIR}/cmake/forbidden-includes.txt")
# GPU SDK headers, banned from core and renderer.
_nayla_pattern_file_re(NAYLA_GPU_SDK_INCLUDE_RE "${CMAKE_SOURCE_DIR}/cmake/forbidden-gpu-sdk-includes.txt")

# PLAT-INV-3(c): no GPU SDK token on a platform backend's include line (quoted or
# angled, any position), and no @import of a GPU or presentation module
# (submodules included, see ADR-011 Decision 6). The architecture test reads the
# same files, so the build check and its rows cannot drift.
_nayla_pattern_file_re(NAYLA_PLATFORM_SDK_INCLUDE_RE "${CMAKE_SOURCE_DIR}/cmake/forbidden-platform-sdk-includes.txt")
_nayla_pattern_file_re(NAYLA_PLATFORM_SDK_IMPORT_RE "${CMAKE_SOURCE_DIR}/cmake/forbidden-platform-sdk-imports.txt")

# Fail the build of `target` if the ERE `pattern` matches under `dir`, except in
# files whose basename matches the ERE `exempt` (pass "" for no exemption).
# `icase` is 1 for a case-insensitive match, "" otherwise.
function(_nayla_forbid target description pattern dir exempt icase)
  # One rule file per check: the pattern, then the exemption. LF, because a
  # carriage return would become part of the pattern and match nothing.
  string(MD5 _id "${target}|${description}|${dir}")
  set(_rule "${CMAKE_BINARY_DIR}/forbid/${_id}.txt")
  file(CONFIGURE OUTPUT "${_rule}" CONTENT "@pattern@\n@exempt@\n" @ONLY NEWLINE_STYLE LF)
  add_custom_command(TARGET ${target} PRE_BUILD
    COMMAND "${NAYLA_BASH}" "${NAYLA_FORBID_PATTERN_SCRIPT}" "${target}" "${description}" "${_rule}" "${dir}" "${icase}"
    VERBATIM
  )
endfunction()

# Turns a literal basename (e.g. "allocator.c") into an anchored ERE that matches
# only that basename. "." is escaped; the other characters in engine file names
# are ERE-neutral.
function(_nayla_literal_basename_re out name)
  if("${name}" STREQUAL "")
    set(${out} "" PARENT_SCOPE)
  else()
    string(REPLACE "." "\\." _re "${name}")
    set(${out} "^${_re}$" PARENT_SCOPE)
  endif()
endfunction()

# No OS or GPU SDK headers in core and renderer, with no exemption.
# Usage: forbid_os_gpu_includes(target dir)
# Custom commands cannot attach to INTERFACE targets, so this is for compiled
# libraries only. The INTERFACE headers (platform api.h, native.h, gpu api.h)
# are checked by the rows in tests/architecture/test_core_invariants.c instead.
function(forbid_os_gpu_includes target dir)
  _nayla_forbid(${target} "forbidden include (PLAT-INV-3(b): OS or platform Vulkan header)" "${NAYLA_FORBIDDEN_INCLUDE_RE}" "${dir}" "" 1)
  _nayla_forbid(${target} "GPU SDK include (vulkan, d3d12, metal)" "${NAYLA_GPU_SDK_INCLUDE_RE}" "${dir}" "" 1)
endfunction()

# PLAT-INV-3(b) for a GPU backend directory. Only surface_<type>.c|.m files may
# include OS headers (ADR-010); every other file is checked. Call it from the
# backend's CMakeLists.txt once the backend exists.
# Usage: forbid_gpu_backend_includes(target dir)
function(forbid_gpu_backend_includes target dir)
  _nayla_forbid(${target} "forbidden include in GPU backend (PLAT-INV-3(b), ADR-010)" "${NAYLA_FORBIDDEN_INCLUDE_RE}" "${dir}" "^surface_(win32|cocoa|x11|wayland)\\.(c|m)$" 1)
endfunction()

# PLAT-INV-3(c) for a platform backend directory (src/platform/<os>/), called
# from src/platform/CMakeLists.txt for the selected backend.
# Usage: forbid_platform_os_sdk(target dir)
function(forbid_platform_os_sdk target dir)
  _nayla_forbid(${target} "GPU SDK token on an include line in platform backend (PLAT-INV-3(c))" "${NAYLA_PLATFORM_SDK_INCLUDE_RE}" "${dir}" "" 1)
  _nayla_forbid(${target} "GPU or presentation @import in platform backend (PLAT-INV-3(c), ADR-011)" "${NAYLA_PLATFORM_SDK_IMPORT_RE}" "${dir}" "" 1)
endfunction()

# No direct allocation calls; engine code goes through EngineAllocator. Case-sensitive.
# Usage: forbid_direct_allocation(target dir [exempt_basename])
function(forbid_direct_allocation target dir)
  _nayla_literal_basename_re(_exempt "${ARGV2}")
  foreach(fn IN ITEMS malloc free calloc realloc aligned_alloc)
    _nayla_forbid(${target} "direct ${fn} call" "\\b${fn}[[:space:]]*\\(" "${dir}" "${_exempt}" "")
  endforeach()
endfunction()

# No direct stream output; engine code goes through the logger. Case-sensitive.
# Usage: forbid_direct_output(target dir [exempt_basename])
function(forbid_direct_output target dir)
  _nayla_literal_basename_re(_exempt "${ARGV2}")
  foreach(fn IN ITEMS printf fprintf puts fputs fwrite)
    _nayla_forbid(${target} "direct ${fn} call" "\\b${fn}[[:space:]]*\\(" "${dir}" "${_exempt}" "")
  endforeach()
  foreach(id IN ITEMS stdout stderr)
    _nayla_forbid(${target} "${id} identifier" "\\b${id}\\b" "${dir}" "${_exempt}" "")
  endforeach()
endfunction()

# Configure-time assertion that `target` does not link `forbidden_target`,
# directly or transitively. `invariant_id` (e.g. PLAT-INV-4) names the rule in
# the error. A grep over a CMakeLists.txt only sees a literal link line; this
# walks the link graph CMake resolved.
# Limitation: a snapshot at call time. Call it after every target it should
# cover has declared its target_link_libraries(). Target names are compared as
# strings, so an ALIAS must be listed by its alias name, and a name that is not
# a target yet is fine as `forbidden_target`.
# Usage: forbid_transitive_link(target forbidden_target invariant_id)
function(forbid_transitive_link target forbidden_target invariant_id)
  if(NOT TARGET ${target})
    message(FATAL_ERROR "forbid_transitive_link: '${target}' is not a target")
  endif()

  set(_visited "")
  set(_queue "${target}")

  while(_queue)
    list(POP_FRONT _queue _current)
    if(_current STREQUAL forbidden_target)
      message(FATAL_ERROR "${invariant_id}: '${target}' links '${forbidden_target}' (directly or transitively) — forbidden")
    endif()
    if(NOT TARGET ${_current} OR _current IN_LIST _visited)
      continue()
    endif()
    list(APPEND _visited "${_current}")

    foreach(_prop IN ITEMS LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
      get_target_property(_libs ${_current} ${_prop})
      if(_libs)
        list(APPEND _queue ${_libs})
      endif()
    endforeach()
  endwhile()
endfunction()
