/* PS5 Account Tools — scan saves and RIF licenses for account IDs. */

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sqlite3.h>

#include "cJSON.h"
#include "content.h"
#include "offact.h"

int sceUserServiceGetUserName(int32_t user_id, char *name, size_t max_size);

#define CONTENT_MAX_USERS       16
#define CONTENT_MAX_IDS         32
#define CONTENT_MAX_EXAMPLES    6
#define CONTENT_MAX_CAND_USERS  4
#define CONTENT_TITLE_MAX       64
#define CONTENT_META_MAX        64
#define CONTENT_MTIME_MAX       32
#define CONTENT_RIF_MAX_BYTES   (4 * 1024 * 1024)

typedef struct {
  uint64_t id;
  int save_count;
  int rif_count;
  char last_mtime[CONTENT_MTIME_MAX];
  char saves[CONTENT_MAX_EXAMPLES][CONTENT_TITLE_MAX];
  int n_saves;
  char rifs[CONTENT_MAX_EXAMPLES][CONTENT_META_MAX];
  int n_rifs;
} id_content_t;

typedef struct {
  uint32_t uid;
  int save_rows;
  int rif_files;
  int unaffiliated_rifs;
  id_content_t ids[CONTENT_MAX_IDS];
  int n_ids;
} user_content_t;

typedef struct {
  uint64_t id;
  int save_count;
  int rif_count;
  int target_save_count;
  int target_rif_count;
  char last_mtime[CONTENT_MTIME_MAX];
  char users[CONTENT_MAX_CAND_USERS][32];
  int n_users;
  char saves[CONTENT_MAX_EXAMPLES][CONTENT_TITLE_MAX];
  int n_saves;
  char rifs[CONTENT_MAX_EXAMPLES][CONTENT_META_MAX];
  int n_rifs;
} candidate_t;


/* ------------------------------------------------------------------ *
 * Small helpers                                                        *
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

static void
copy_text(char *dst, size_t cap, const char *src) {
  if(!cap) return;
  if(!src) { dst[0] = '\0'; return; }
  snprintf(dst, cap, "%s", src);
}

static int
valid_account_id(uint64_t id) {
  return id != 0 && id != UINT64_MAX;
}

static uint32_t
read_be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint64_t
read_be64(const uint8_t *p) {
  return ((uint64_t)read_be32(p) << 32) | read_be32(p + 4);
}

static uint32_t
read_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
         ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t
read_le64(const uint8_t *p) {
  return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

/* Copy display text (titles, user names) as valid UTF-8, replacing control or
   malformed bytes with '?', and never truncating in the middle of a sequence.
   This keeps the JSON emitted for the UI parseable. */
static void
copy_display(char *dst, size_t cap, const char *src) {
  if(!cap) return;
  if(!src) { dst[0] = '\0'; return; }
  const unsigned char *p = (const unsigned char *)src;
  size_t o = 0;
  while(*p && o + 1 < cap) {
    unsigned char c = *p;
    if(c < 0x80) {
      dst[o++] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
      p++;
      continue;
    }
    int n = 0;
    if(c >= 0xC2 && c <= 0xDF) n = 2;
    else if(c >= 0xE0 && c <= 0xEF) n = 3;
    else if(c >= 0xF0 && c <= 0xF4) n = 4;

    int ok = n > 0 && p[1] >= 0x80 && p[1] <= 0xBF;
    if(ok && n >= 3) ok = p[2] >= 0x80 && p[2] <= 0xBF;
    if(ok && n == 4) ok = p[3] >= 0x80 && p[3] <= 0xBF;
    if(ok && n == 3) {
      if(c == 0xE0 && p[1] < 0xA0) ok = 0;
      if(c == 0xED && p[1] > 0x9F) ok = 0;
    }
    if(ok && n == 4) {
      if(c == 0xF0 && p[1] < 0x90) ok = 0;
      if(c == 0xF4 && p[1] > 0x8F) ok = 0;
    }
    if(!ok) {
      dst[o++] = '?';
      p++;
      continue;
    }
    if(o + (size_t)n >= cap) break;
    memcpy(dst + o, p, (size_t)n);
    o += (size_t)n;
    p += n;
  }
  dst[o] = '\0';
}

static void
get_user_name(uint32_t uid, char out[32]) {
  char tmp[32] = {0};
  if(sceUserServiceGetUserName((int32_t)uid, tmp, sizeof(tmp)) == 0 && tmp[0]) {
    copy_display(out, 32, tmp);
  } else {
    snprintf(out, 32, "User %08x", uid);
  }
}

static id_content_t *
get_id_content(user_content_t *uc, uint64_t id) {
  for(int i = 0; i < uc->n_ids; i++)
    if(uc->ids[i].id == id) return &uc->ids[i];
  if(uc->n_ids >= CONTENT_MAX_IDS) return NULL;
  id_content_t *it = &uc->ids[uc->n_ids++];
  memset(it, 0, sizeof(*it));
  it->id = id;
  return it;
}

static void
add_example(char examples[][CONTENT_TITLE_MAX], int *count, const char *value) {
  if(!value || !value[0] || *count >= CONTENT_MAX_EXAMPLES) return;
  for(int i = 0; i < *count; i++)
    if(!strcmp(examples[i], value)) return;
  copy_text(examples[*count], CONTENT_TITLE_MAX, value);
  (*count)++;
}


/* ------------------------------------------------------------------ *
 * Save databases                                                       *
 * ------------------------------------------------------------------ */

static int
column_u64(sqlite3_stmt *st, int col, uint64_t *out) {
  int type = sqlite3_column_type(st, col);
  if(type == SQLITE_INTEGER) {
    *out = (uint64_t)sqlite3_column_int64(st, col);
    return 1;
  }
  if(type == SQLITE_TEXT) {
    const char *s = (const char *)sqlite3_column_text(st, col);
    if(!s || !*s) return 0;
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 0);
    if(end == s) return 0;
    *out = (uint64_t)v;
    return 1;
  }
  return 0;
}

static void
scan_save_db(user_content_t *uc, const char *path) {
  sqlite3 *db = NULL;
  if(sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
    if(db) sqlite3_close(db);
    return;
  }
  sqlite3_busy_timeout(db, 250);

  sqlite3_stmt *st = NULL;
  int mode = 0;
  int rc = sqlite3_prepare_v2(db,
      "SELECT account_id, title_id, main_title, mtime FROM savedata "
      "ORDER BY mtime DESC", -1, &st, NULL);
  if(rc != SQLITE_OK) {
    mode = 1;
    rc = sqlite3_prepare_v2(db,
        "SELECT account_id, title_id, main_title FROM savedata",
        -1, &st, NULL);
  }
  if(rc != SQLITE_OK) {
    mode = 2;
    rc = sqlite3_prepare_v2(db,
        "SELECT account_id, title_id FROM savedata", -1, &st, NULL);
  }
  if(rc != SQLITE_OK) {
    sqlite3_close(db);
    return;
  }

  while((rc = sqlite3_step(st)) == SQLITE_ROW) {
    uint64_t id = 0;
    int have_id = column_u64(st, 0, &id);
    uc->save_rows++;

    if(!have_id || !valid_account_id(id)) continue;
    id_content_t *it = get_id_content(uc, id);
    if(!it) continue;
    it->save_count++;

    char title[CONTENT_TITLE_MAX] = {0};
    const char *main_title = mode <= 1
        ? (const char *)sqlite3_column_text(st, 2) : NULL;
    const char *title_id = (const char *)sqlite3_column_text(st, 1);
    if(main_title && main_title[0]) copy_display(title, sizeof(title), main_title);
    else if(title_id && title_id[0]) copy_display(title, sizeof(title), title_id);
    if(title[0]) add_example(it->saves, &it->n_saves, title);

    if(mode == 0) {
      const char *mt = (const char *)sqlite3_column_text(st, 3);
      if(mt && mt[0] && strcmp(mt, it->last_mtime) > 0)
        copy_text(it->last_mtime, sizeof(it->last_mtime), mt);
    }
  }

  sqlite3_finalize(st);
  sqlite3_close(db);
}


/* ------------------------------------------------------------------ *
 * RIF / RIFA licenses                                                 *
 * ------------------------------------------------------------------ */

static uint8_t *
read_whole_file(const char *path, size_t *size_out) {
  int fd = open(path, O_RDONLY);
  if(fd < 0) return NULL;
  struct stat st;
  if(fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
     st.st_size <= 0 || (uint64_t)st.st_size > CONTENT_RIF_MAX_BYTES) {
    close(fd);
    return NULL;
  }
  size_t size = (size_t)st.st_size;
  uint8_t *buf = malloc(size);
  if(!buf) { close(fd); return NULL; }
  size_t got = 0;
  while(got < size) {
    ssize_t n = read(fd, buf + got, size - got);
    if(n <= 0) break;
    got += (size_t)n;
  }
  close(fd);
  if(got != size) { free(buf); return NULL; }
  *size_out = size;
  return buf;
}

static void
sanitize_content_id(char *s, size_t cap, const char *fallback) {
  if(!s[0]) {
    copy_text(s, cap, fallback);
    return;
  }
  int last = (int)strlen(s) - 1;
  while(last >= 0 && (s[last] == ' ' || s[last] == '\t' ||
                      s[last] == '\r' || s[last] == '\n')) {
    s[last--] = '\0';
  }
  for(char *p = s; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if(c < 0x20 || c > 0x7e) *p = '?';
  }
}

static void
add_rif_record(user_content_t *uc, const uint8_t *buf, size_t size,
               const char *fallback) {
  if(size < 0x54 || memcmp(buf, "RIF\0", 4) != 0) return;

  uint64_t id = read_be64(buf + 8);
  if(!valid_account_id(id)) {
    uc->unaffiliated_rifs++;
    return;
  }

  char content[0x24 + 1];
  memcpy(content, buf + 0x20, 0x24);
  content[0x24] = '\0';
  sanitize_content_id(content, sizeof(content), fallback);

  id_content_t *it = get_id_content(uc, id);
  if(!it) return;
  it->rif_count++;
  add_example(it->rifs, &it->n_rifs, content);
}

static void
parse_rif_data(user_content_t *uc, const uint8_t *buf, size_t size,
               const char *path, const char *filename) {
  if(size < 4) return;

  if(memcmp(buf, "RIF\0", 4) == 0) {
    add_rif_record(uc, buf, size, filename);
    return;
  }
  if(memcmp(buf, "rifa", 4) != 0 || size < 0x400) return;

  char idx_path[PATH_MAX];
  copy_text(idx_path, sizeof(idx_path), path);
  size_t plen = strlen(idx_path);
  if(plen > 4 && !strcasecmp(idx_path + plen - 4, ".rif")) {
    copy_text(idx_path + plen - 4, sizeof(idx_path) - (plen - 4), ".idx");
  } else {
    snprintf(idx_path + plen, sizeof(idx_path) - plen, ".idx");
  }

  size_t idx_size = 0;
  uint8_t *idx = read_whole_file(idx_path, &idx_size);
  int parsed = 0;
  if(idx && idx_size >= 0x20 && memcmp(idx, "xdir", 4) == 0) {
    uint32_t count = read_le32(idx + 4);
    if(count > 4096) count = 4096;
    for(uint32_t i = 0; i < count; i++) {
      size_t entry = 0x20 + (size_t)i * 0x30;
      if(entry + 0x30 > idx_size) break;
      uint64_t off = read_le64(idx + entry + 0x10);
      uint64_t rsz = read_le64(idx + entry + 0x18);
      if(off > size || rsz > size - off || rsz < 0x54) continue;
      if(memcmp(buf + off, "RIF\0", 4) != 0) continue;
      add_rif_record(uc, buf + off, (size_t)rsz, filename);
      parsed++;
    }
  }
  if(idx) free(idx);

  if(!parsed) {
    for(size_t off = 0x400; off + 0x54 <= size; off += 0x400) {
      if(memcmp(buf + off, "RIF\0", 4) == 0)
        add_rif_record(uc, buf + off, size - off, filename);
    }
  }
}

static void
scan_license_dir(user_content_t *uc, const char *dir) {
  DIR *d = opendir(dir);
  if(!d) return;
  struct dirent *ent;
  while((ent = readdir(d)) != NULL) {
    size_t n = strlen(ent->d_name);
    if(n <= 4 || strcasecmp(ent->d_name + n - 4, ".rif") != 0) continue;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
    struct stat st;
    if(stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
    uc->rif_files++;
    size_t size = 0;
    uint8_t *buf = read_whole_file(path, &size);
    if(!buf) continue;
    parse_rif_data(uc, buf, size, path, ent->d_name);
    free(buf);
  }
  closedir(d);
}

static void
scan_user_content(uint32_t uid, user_content_t *uc) {
  memset(uc, 0, sizeof(*uc));
  uc->uid = uid;

  char path[PATH_MAX];
  snprintf(path, sizeof(path),
           "/system_data/savedata_prospero/%08x/db/user/savedata.db", uid);
  scan_save_db(uc, path);
  snprintf(path, sizeof(path),
           "/system_data/savedata/%08x/db/user/savedata.db", uid);
  scan_save_db(uc, path);
  snprintf(path, sizeof(path), "/user/home/%08x/license", uid);
  scan_license_dir(uc, path);
}


/* ------------------------------------------------------------------ *
 * JSON helpers                                                         *
 * ------------------------------------------------------------------ */

static void
add_id_strings(cJSON *obj, uint64_t id) {
  char hex[24], dec[24], b64[16];
  uint8_t raw[8];
  memcpy(raw, &id, sizeof(raw));
  snprintf(hex, sizeof(hex), "0x%016llx", (unsigned long long)id);
  snprintf(dec, sizeof(dec), "%llu", (unsigned long long)id);
  base64_8(raw, b64);
  cJSON_AddStringToObject(obj, "accountId", hex);
  cJSON_AddStringToObject(obj, "accountIdDec", dec);
  cJSON_AddStringToObject(obj, "accountIdB64", b64);
}

static cJSON *
string_array(char examples[][CONTENT_TITLE_MAX], int count) {
  cJSON *arr = cJSON_CreateArray();
  if(!arr) return NULL;
  for(int i = 0; i < count; i++) {
    cJSON *s = cJSON_CreateString(examples[i]);
    if(s) cJSON_AddItemToArray(arr, s);
  }
  return arr;
}

static char *
print_json(cJSON *root) {
  if(!root) return NULL;
  char *out = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);
  return out;
}

char *
content_user_json(uint32_t uid) {
  user_content_t uc;
  scan_user_content(uid, &uc);

  cJSON *root = cJSON_CreateObject();
  if(!root) return NULL;

  char uid_hex[16];
  snprintf(uid_hex, sizeof(uid_hex), "0x%08X", uid);
  char uname[32];
  get_user_name(uid, uname);
  cJSON_AddNumberToObject(root, "userId", (double)uid);
  cJSON_AddStringToObject(root, "userIdHex", uid_hex);
  cJSON_AddStringToObject(root, "userName", uname);
  cJSON_AddNumberToObject(root, "saves", uc.save_rows);
  cJSON_AddNumberToObject(root, "rifFiles", uc.rif_files);
  cJSON_AddNumberToObject(root, "unaffiliatedRifs", uc.unaffiliated_rifs);

  cJSON *ids = cJSON_CreateArray();
  if(!ids) { cJSON_Delete(root); return NULL; }
  cJSON_AddItemToObject(root, "ids", ids);
  for(int i = 0; i < uc.n_ids; i++) {
    id_content_t *it = &uc.ids[i];
    cJSON *obj = cJSON_CreateObject();
    if(!obj) continue;
    add_id_strings(obj, it->id);
    cJSON_AddNumberToObject(obj, "saveCount", it->save_count);
    cJSON_AddNumberToObject(obj, "rifCount", it->rif_count);
    cJSON_AddStringToObject(obj, "lastMtime", it->last_mtime);
    cJSON *saves = string_array(it->saves, it->n_saves);
    cJSON *rifs = string_array(it->rifs, it->n_rifs);
    if(saves) cJSON_AddItemToObject(obj, "saves", saves);
    if(rifs) cJSON_AddItemToObject(obj, "rifs", rifs);
    cJSON_AddItemToArray(ids, obj);
  }
  return print_json(root);
}

int
content_user_has_content(uint32_t uid) {
  user_content_t uc;
  scan_user_content(uid, &uc);
  return uc.save_rows > 0 || uc.rif_files > 0 || uc.n_ids > 0;
}


/* ------------------------------------------------------------------ *
 * Unused account-id candidates                                         *
 * ------------------------------------------------------------------ */

static int
add_uid(uint32_t *uids, int n, uint32_t uid) {
  if(uid == 0) return n;
  for(int i = 0; i < n; i++)
    if(uids[i] == uid) return n;
  if(n >= CONTENT_MAX_USERS) return n;
  uids[n] = uid;
  return n + 1;
}

static int
collect_uids(uint32_t target_uid, uint32_t *uids) {
  int n = add_uid(uids, 0, target_uid);
  DIR *d = opendir("/user/home");
  if(d) {
    struct dirent *ent;
    while((ent = readdir(d)) != NULL && n < CONTENT_MAX_USERS) {
      const char *name = ent->d_name;
      if(strlen(name) != 8) continue;
      int ok = 1;
      for(int i = 0; i < 8; i++)
        if(!isxdigit((unsigned char)name[i])) { ok = 0; break; }
      if(!ok) continue;
      uint32_t uid = (uint32_t)strtoul(name, NULL, 16);
      n = add_uid(uids, n, uid);
    }
    closedir(d);
  }
  return n;
}

static candidate_t *
get_candidate(candidate_t *cands, int *n_cands, uint64_t id) {
  for(int i = 0; i < *n_cands; i++)
    if(cands[i].id == id) return &cands[i];
  if(*n_cands >= CONTENT_MAX_IDS) return NULL;
  candidate_t *c = &cands[(*n_cands)++];
  memset(c, 0, sizeof(*c));
  c->id = id;
  return c;
}

static int
id_in_use(uint64_t id) {
  for(int s = 1; s <= OFFACT_SLOT_COUNT; s++) {
    uint64_t sid = 0;
    if(offact_get_id(s, &sid) == 0 && sid == id) return 1;
  }
  return 0;
}

static int
candidate_cmp(const void *pa, const void *pb) {
  const candidate_t *a = *(const candidate_t * const *)pa;
  const candidate_t *b = *(const candidate_t * const *)pb;
  int at = (a->target_save_count + a->target_rif_count) > 0;
  int bt = (b->target_save_count + b->target_rif_count) > 0;
  if(at != bt) return bt - at;
  int ac = a->save_count + a->rif_count;
  int bc = b->save_count + b->rif_count;
  if(ac != bc) return bc - ac;
  int m = strcmp(b->last_mtime, a->last_mtime);
  if(m) return m;
  return a->id < b->id ? -1 : (a->id > b->id ? 1 : 0);
}

char *
content_candidates_json(uint32_t target_uid) {
  uint32_t uids[CONTENT_MAX_USERS];
  int n_uids = collect_uids(target_uid, uids);

  candidate_t *cands = calloc(CONTENT_MAX_IDS, sizeof(*cands));
  if(!cands) return NULL;
  int n_cands = 0;

  for(int ui = 0; ui < n_uids; ui++) {
    user_content_t uc;
    scan_user_content(uids[ui], &uc);
    char uname[32];
    get_user_name(uc.uid, uname);

    for(int ii = 0; ii < uc.n_ids; ii++) {
      id_content_t *it = &uc.ids[ii];
      if(!valid_account_id(it->id)) continue;
      candidate_t *c = get_candidate(cands, &n_cands, it->id);
      if(!c) continue;
      c->save_count += it->save_count;
      c->rif_count += it->rif_count;
      if(uc.uid == target_uid) {
        c->target_save_count += it->save_count;
        c->target_rif_count += it->rif_count;
      }
      int seen = 0;
      for(int j = 0; j < c->n_users; j++)
        if(!strcmp(c->users[j], uname)) { seen = 1; break; }
      if(!seen && c->n_users < CONTENT_MAX_CAND_USERS)
        copy_text(c->users[c->n_users++], 32, uname);
      for(int j = 0; j < it->n_saves; j++)
        add_example(c->saves, &c->n_saves, it->saves[j]);
      for(int j = 0; j < it->n_rifs; j++)
        add_example(c->rifs, &c->n_rifs, it->rifs[j]);
      if(strcmp(it->last_mtime, c->last_mtime) > 0)
        copy_text(c->last_mtime, sizeof(c->last_mtime), it->last_mtime);
    }
  }

  candidate_t **sorted = calloc((size_t)(n_cands > 0 ? n_cands : 1),
                                sizeof(*sorted));
  int n_sorted = 0;
  if(sorted) {
    for(int i = 0; i < n_cands; i++)
      if(!id_in_use(cands[i].id)) sorted[n_sorted++] = &cands[i];
    qsort(sorted, (size_t)n_sorted, sizeof(*sorted), candidate_cmp);
  }

  cJSON *root = cJSON_CreateObject();
  if(!root) {
    free(sorted);
    free(cands);
    return NULL;
  }
  cJSON *arr = cJSON_CreateArray();
  if(!arr) {
    cJSON_Delete(root);
    free(sorted);
    free(cands);
    return NULL;
  }
  cJSON_AddItemToObject(root, "candidates", arr);

  for(int i = 0; i < n_sorted; i++) {
    candidate_t *c = sorted[i];
    cJSON *obj = cJSON_CreateObject();
    if(!obj) continue;
    add_id_strings(obj, c->id);
    cJSON_AddNumberToObject(obj, "saveCount", c->save_count);
    cJSON_AddNumberToObject(obj, "rifCount", c->rif_count);
    cJSON_AddNumberToObject(obj, "targetSaveCount", c->target_save_count);
    cJSON_AddNumberToObject(obj, "targetRifCount", c->target_rif_count);
    cJSON_AddBoolToObject(obj, "target",
        (c->target_save_count + c->target_rif_count) > 0);
    cJSON_AddStringToObject(obj, "lastMtime", c->last_mtime);
    cJSON *users = cJSON_CreateArray();
    if(users) {
      for(int j = 0; j < c->n_users; j++) {
        cJSON *s = cJSON_CreateString(c->users[j]);
        if(s) cJSON_AddItemToArray(users, s);
      }
      cJSON_AddItemToObject(obj, "users", users);
    }
    cJSON *saves = string_array(c->saves, c->n_saves);
    cJSON *rifs = string_array(c->rifs, c->n_rifs);
    if(saves) cJSON_AddItemToObject(obj, "saves", saves);
    if(rifs) cJSON_AddItemToObject(obj, "rifs", rifs);
    cJSON_AddItemToArray(arr, obj);
  }

  free(sorted);
  free(cands);
  return print_json(root);
}
