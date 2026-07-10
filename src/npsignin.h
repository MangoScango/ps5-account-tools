/* PS5 Account Tools — in-process NP fake sign-in / sign-out.
 *
 * A PS5-only reimplementation of earthonion's np-fake-signin, run inside the
 * PS5 Account Tools process instead of as a spawned ELF. On PS5 the payload only
 * writes auth.dat + config.dat and sets sceRegMgr keys — no HMAC key, no
 * account.dat/token.dat, and no ShellCore memory patch (all PS4-only). That
 * makes it safe to run directly with the escalated creds we already hold.
 *
 * These operate on an explicit local user (userId + name), so the accounts
 * page can act on any account, not just the foreground one. Requires the
 * account to be offline-activated first (non-zero account id in its slot).
 */

#pragma once

#include <stdint.h>

typedef struct {
  int      ok;
  char     message[192];
  uint32_t user_id;
  char     user_name[24];
  int      slot;         /* activation slot 1..16, or 0 if none */
  uint64_t account_id;   /* offline-activation account id from the registry */
  int      activated;    /* account id set + activation flags present */
  int      signed_in;    /* current sign-in flag state */
} npsignin_result_t;

/* Fill activation / sign-in status for the given user. */
int npsignin_status(uint32_t uid, const char *name, npsignin_result_t *out);

/* Perform the fake sign-in for the given user. */
int npsignin_signin(uint32_t uid, const char *name, npsignin_result_t *out);

/* Reverse the fake sign-in: clear the registry sign-in state and delete the
   forged NP files. Leaves the offline-activation account id intact. */
int npsignin_signout(uint32_t uid, const char *name, npsignin_result_t *out);
