/* PS5 Account Tools — unified account view + actions. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "accounts.h"
#include "content.h"
#include "npsignin.h"
#include "offact.h"


/* ------------------------------------------------------------------ *
 * SceUserService                                                       *
 * ------------------------------------------------------------------ */

typedef struct { int32_t user_id[4]; } login_list_t;

int sceUserServiceGetLoginUserIdList(login_list_t *list);
int sceUserServiceGetUserName(int32_t user_id, char *name, size_t max_size);


/* ------------------------------------------------------------------ *
 * Helpers                                                              *
 * ------------------------------------------------------------------ */

static const char b64tab[] =
  "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void
base64_8(const uint8_t *in, char *out) {
  size_t i, j;
  for(i = 0, j = 0; i < 8; ) {
    uint32_t o0 = in[i++];
    uint32_t o1 = i < 8 ? in[i++] : 0;
    uint32_t o2 = i < 8 ? in[i++] : 0;
    uint32_t v = (o0 << 16) | (o1 << 8) | o2;
    out[j++] = b64tab[(v >> 18) & 63];
    out[j++] = b64tab[(v >> 12) & 63];
    out[j++] = (i >= 9) ? '=' : b64tab[(v >> 6) & 63];
    out[j++] = (i >= 8) ? '=' : b64tab[(v) & 63];
  }
  out[j] = '\0';
}

/* Append a JSON-escaped string. Returns chars written. */
static int
esc_json(char *dst, size_t cap, const char *src) {
  int o = 0;
  for(int i = 0; src[i] && o < (int)cap - 2; i++) {
    char c = src[i];
    if(c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = c; }
    else if((unsigned char)c < 0x20) { /* skip control chars */ }
    else dst[o++] = c;
  }
  dst[o] = 0;
  return o;
}

static int
slot_for_name(const char *name) {
  if(!name || !name[0]) return 0;
  for(int s = 1; s <= OFFACT_SLOT_COUNT; s++) {
    char b[OFFACT_NAME_MAX] = {0};
    if(offact_get_name(s, b) == 0 && b[0] && !strcmp(b, name)) return s;
  }
  return 0;
}


/* Emit one account object into buf. Returns chars written (excluding NUL). */
static int
account_obj(char *buf, size_t cap, uint32_t uid, const char *name) {
  npsignin_result_t st;
  npsignin_status(uid, name, &st);

  char ename[OFFACT_NAME_MAX * 2];
  esc_json(ename, sizeof(ename), name[0] ? name : "");

  char idhex[24] = "", idb64[16] = "", iddec[24] = "";
  if(st.account_id) {
    uint8_t raw[8];
    memcpy(raw, &st.account_id, 8);
    snprintf(idhex, sizeof(idhex), "0x%016llx", (unsigned long long)st.account_id);
    base64_8(raw, idb64);
    snprintf(iddec, sizeof(iddec), "%llu", (unsigned long long)st.account_id);
  }

  /* The id that "Activate" would assign if none is set yet. */
  char derived[24] = "";
  if(!st.account_id && name[0]) {
    uint64_t d = offact_gen_id(name);
    snprintf(derived, sizeof(derived), "0x%016llx", (unsigned long long)d);
  }

  return snprintf(buf, cap,
    "{\"userId\":%u,\"userIdHex\":\"0x%08X\",\"name\":\"%s\",\"slot\":%d,"
    "\"activated\":%s,\"signedIn\":%s,"
    "\"accountId\":\"%s\",\"accountIdB64\":\"%s\",\"accountIdDec\":\"%s\","
    "\"derivedId\":\"%s\"}",
    uid, uid, ename, st.slot,
    st.activated ? "true" : "false",
    st.signed_in ? "true" : "false",
    idhex, idb64, iddec, derived);
}


/* ------------------------------------------------------------------ *
 * Public API                                                          *
 * ------------------------------------------------------------------ */

char *
accounts_list_json(void) {
  login_list_t list;
  memset(&list, 0, sizeof(list));
  sceUserServiceGetLoginUserIdList(&list);

  size_t cap = 4096;
  char *buf = malloc(cap);
  if(!buf) return NULL;
  int len = snprintf(buf, cap, "{\"ok\":true,\"accounts\":[");

  int first = 1;
  for(int i = 0; i < 4; i++) {
    int32_t uid = list.user_id[i];
    if(uid <= 0) continue;
    char name[24] = {0};
    sceUserServiceGetUserName(uid, name, sizeof(name));

    char obj[1024];
    int n = account_obj(obj, sizeof(obj), (uint32_t)uid, name);
    if(n <= 0) continue;
    if(len + n + 4 >= (int)cap) break;
    len += snprintf(buf + len, cap - len, "%s%s", first ? "" : ",", obj);
    first = 0;
  }

  snprintf(buf + len, cap - len, "]}");
  return buf;
}

char *
accounts_action(const char *action, uint32_t user_id, uint64_t custom_id,
                int confirm) {
  char name[24] = {0};
  sceUserServiceGetUserName((int32_t)user_id, name, sizeof(name));

  int ok = 0;
  char message[192] = "";
  npsignin_result_t st;

  /* Deactivating an account with saves or licenses tied to it can break game
     launches. Make the caller explicitly confirm before clearing the ID. */
  if(!strcmp(action, "deactivate") && !confirm &&
     content_user_has_content(user_id)) {
    char *content = content_user_json(user_id);
    size_t cap = 512 + (content ? strlen(content) : 2);
    char *buf = malloc(cap);
    if(!buf) { if(content) free(content); return NULL; }
    snprintf(buf, cap,
      "{\"ok\":false,\"needsConfirm\":true,"
      "\"message\":\"active content is tied to this account ID — confirm deactivation\","
      "\"content\":%s}", content ? content : "{}");
    if(content) free(content);
    return buf;
  }

  if(!strcmp(action, "activate")) {
    int slot = slot_for_name(name);
    if(slot <= 0) {
      snprintf(message, sizeof(message), "no registry slot for this user");
    } else if(offact_activate(slot, custom_id) == 0) {
      ok = 1;
      snprintf(message, sizeof(message),
               "activated %s — you can sign in now", name);
    } else {
      snprintf(message, sizeof(message), "activation failed");
    }
    npsignin_status(user_id, name, &st);
  } else if(!strcmp(action, "deactivate")) {
    int slot = slot_for_name(name);
    if(slot > 0 && offact_clear(slot) == 0) {
      ok = 1;
      snprintf(message, sizeof(message), "deactivated %s", name);
    } else {
      snprintf(message, sizeof(message), "deactivate failed");
    }
    npsignin_status(user_id, name, &st);
  } else if(!strcmp(action, "signin")) {
    npsignin_signin(user_id, name, &st);
    ok = st.ok;
    snprintf(message, sizeof(message), "%s", st.message);
  } else if(!strcmp(action, "signout")) {
    npsignin_signout(user_id, name, &st);
    ok = st.ok;
    snprintf(message, sizeof(message), "%s", st.message);
  } else {
    npsignin_status(user_id, name, &st);
    snprintf(message, sizeof(message), "unknown action");
  }

  char obj[1024];
  account_obj(obj, sizeof(obj), user_id, name);

  char emsg[384];
  esc_json(emsg, sizeof(emsg), message);

  size_t cap = 2048;
  char *buf = malloc(cap);
  if(!buf) return NULL;
  snprintf(buf, cap,
    "{\"ok\":%s,\"message\":\"%s\",\"account\":%s}",
    ok ? "true" : "false", emsg, obj);
  return buf;
}
