/* SPDX-License-Identifier: MIT */
#include "xxemul_os2_profile.h"

int xxemul_os2_empty_profile_query(uint32_t handle, int has_application, int has_key, uint32_t *pm_error)
{
    /* HINI_PROFILE=0, HINI_USERPROFILE=-1, HINI_SYSTEMPROFILE=-2.
     * PrfOpenProfile handles and null-name enumeration are not modeled. */
    if (!pm_error || !has_application || !has_key ||
        (handle != 0u && handle != UINT32_MAX && handle != UINT32_MAX - 1u)) return 0;
    *pm_error = 0x1304u; /* PMERR_NOT_IN_IDX */
    return 1;
}
