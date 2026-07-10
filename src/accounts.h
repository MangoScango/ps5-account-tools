/* PS5 Account Tools — unified account view.
 *
 * Joins the local login users with their offline-activation slot and NP
 * sign-in state into a single list, and dispatches per-account actions
 * (activate / deactivate / sign-in / sign-out). All in-process.
 */

#pragma once

#include <stdint.h>

/* JSON: {"ok":true,"accounts":[{...}, ...]}. Caller frees. */
char *accounts_list_json(void);

/* action = "activate" | "deactivate" | "signin" | "signout".
   Returns {"ok":bool,"message":"...","account":{...}}. Caller frees. */
char *accounts_action(const char *action, uint32_t user_id);
