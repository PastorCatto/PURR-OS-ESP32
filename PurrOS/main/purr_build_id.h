/*
 * purr_build_id.h - the git commit id of a beta build (Kconfig PURR_BETA_BUILD). The signed version of an image stays numeric ("1.3.1"); this is a separate
 * string for a person: "a1b2c3d4", or "a1b2c3d4-dirty" when the tree had uncommitted changes. A stable build has none.
 */
#pragma once

#ifndef PURR_GIT_ID
#define PURR_GIT_ID ""
#endif

/* "" on a stable build; on a beta build the commit id, or "unknown" when the build could not find one. Never NULL. */
static inline const char *purr_build_id(void)
{
#if CONFIG_PURR_BETA_BUILD
    return PURR_GIT_ID[0] != '\0' ? PURR_GIT_ID : "unknown";
#else
    return "";
#endif
}
