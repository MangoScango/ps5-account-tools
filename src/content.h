/* PS5 Account Tools — scan saves and RIF licenses for account IDs.
 *
 * Saves live in per-user SQLite databases and retain the account ID they were
 * created under even after the registry account ID changes. Per-user RIF
 * licenses carry an account ID in their header. Both are used to warn before
 * deactivation and to suggest unused account IDs when reactivating a user.
 */

#pragma once

#include <stdint.h>

/* Returns JSON (caller frees) describing saves and per-user RIF licenses for
 * one local user:
 *   {"userId":...,"userName":"...","saves":N,"rifFiles":N,
 *    "unaffiliatedRifs":N,"ids":[{"accountId":"0x...","accountIdDec":"...",
 *    "accountIdB64":"...","saveCount":N,"rifCount":N,"lastMtime":"...",
 *    "saves":["..."],"rifs":["..."]}]}
 * Returns NULL on allocation failure.
 */
char *content_user_json(uint32_t user_id);

/* 1 if the user has any saves or per-user RIF files, 0 otherwise. */
int content_user_has_content(uint32_t user_id);

/* Returns JSON (caller frees) with account IDs found in saves/RIFs that are
 * not currently assigned to any registry slot:
 *   {"candidates":[{"accountId":"0x...","accountIdDec":"...",
 *    "accountIdB64":"...","saveCount":N,"rifCount":N,"targetSaveCount":N,
 *    "targetRifCount":N,"users":["..."],"lastMtime":"...",
 *    "saves":["..."],"rifs":["..."]}]}
 * Content belonging to target_user_id is counted separately and ranked first.
 * Returns NULL on allocation failure.
 */
char *content_candidates_json(uint32_t target_user_id);
