/* Fails to compile when nayla_target_hardening (cmake/Common.cmake) does not
 * reach the build. Only options that predefine a macro can be seen from here:
 * not the linker options, -fstack-clash-protection, -fstrict-flex-arrays or
 * anything of MSVC. */
#if defined(__GNUC__)
#if defined(NAYLA_EXPECT_fstack_protector_strong) && !defined(__SSP_STRONG__)
#error "no -fstack-protector-strong"
#endif
#if defined(__ELF__) && !defined(__PIE__)
#error "not position-independent"
#endif
/* A universal build probes all its architectures at once, so the two branch
 * options are also guarded by the architecture of this compile. */
#if defined(__aarch64__) && defined(NAYLA_EXPECT_mbranch_protection_standard) && !defined(__ARM_FEATURE_PAC_DEFAULT)
#error "no -mbranch-protection"
#endif
#if defined(__x86_64__) && defined(NAYLA_EXPECT_fcf_protection_full) && !defined(__CET__)
#error "no -fcf-protection"
#endif
#if defined(NAYLA_EXPECT_FORTIFY)
#if !defined(_FORTIFY_SOURCE) || _FORTIFY_SOURCE != NAYLA_EXPECT_FORTIFY
#error "no _FORTIFY_SOURCE in an optimized build"
#endif
#endif
#endif

int main(void)
{
    return 0;
}
