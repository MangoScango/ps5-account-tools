/* PS5 Account Tools — minimal system support API.
 *
 * Standalone replacement for elf-arsenal's src/sys.h. Declares only the
 * handful of helpers this payload actually uses; everything runs in-process
 * so there is no launcher/spawn surface.
 */

#pragma once

#include <stdint.h>
#include <stddef.h>

/* Foreground (currently-selected) local user. Writes the user name into
   name_out (may be NULL) and returns the 32-bit userId, or 0 if none. */
uint32_t sys_get_foreground_user(char *name_out, size_t name_out_size);
