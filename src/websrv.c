/* PS5 Account Tools — minimal libmicrohttpd web server.
 *
 * Serves a single-page account manager plus the avatar API.
 */

#include <errno.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <stdatomic.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <microhttpd.h>

#include "accounts.h"
#include "avatar.h"
#include "content.h"
#include "websrv.h"

int sceSystemServiceLaunchWebBrowser(const char *uri, void *param);


/* ------------------------------------------------------------------ *
 * Embedded UI asset (path resolved relative to the build directory).  *
 * ------------------------------------------------------------------ */

#define INCASSET(name, file)                    \
  __asm__(".section .rodata\n"                  \
          ".global " #name "\n"                 \
          ".global " #name "_end\n"             \
          ".global " #name "_size\n"            \
          ".align 16\n"                         \
          #name ":\n"                           \
          ".incbin \"" file "\"\n"              \
          #name "_end:\n"                       \
          #name "_size:\n"                      \
          ".quad " #name "_end - " #name "\n"   \
          ".previous\n");                       \
  extern const uint8_t name[];                  \
  extern const size_t name##_size;

INCASSET(index_html, "assets/index.html");


typedef struct {
  void *avatar_upload_state;
} conn_state_t;

/* Set by GET /api/exit; websrv_listen() polls it to shut down cleanly. */
static atomic_int g_stop = 0;


enum MHD_Result
websrv_queue_response(struct MHD_Connection *conn, unsigned int status,
                      struct MHD_Response *resp) {
  MHD_add_response_header(resp, MHD_HTTP_HEADER_ACCESS_CONTROL_ALLOW_ORIGIN,
                          "*");
  return MHD_queue_response(conn, status, resp);
}


static enum MHD_Result
serve_static(struct MHD_Connection *conn, const void *data, size_t size,
             const char *mime) {
  struct MHD_Response *resp =
      MHD_create_response_from_buffer(size, (void*)data,
                                      MHD_RESPMEM_PERSISTENT);
  if(!resp) return MHD_NO;
  MHD_add_response_header(resp, MHD_HTTP_HEADER_CONTENT_TYPE, mime);
  MHD_add_response_header(resp, MHD_HTTP_HEADER_CACHE_CONTROL,
                          "no-store, must-revalidate");
  enum MHD_Result ret = websrv_queue_response(conn, MHD_HTTP_OK, resp);
  MHD_destroy_response(resp);
  return ret;
}

/* Serve a malloc'd (freed by MHD) or persistent JSON body. */
static enum MHD_Result
serve_json_text(struct MHD_Connection *conn, unsigned int status,
                const char *body, size_t len, int must_free) {
  enum MHD_ResponseMemoryMode mode = must_free ? MHD_RESPMEM_MUST_FREE
                                               : MHD_RESPMEM_PERSISTENT;
  struct MHD_Response *resp = MHD_create_response_from_buffer(len,
                                (void*)body, mode);
  if(!resp) { if(must_free) free((void*)body); return MHD_NO; }
  MHD_add_response_header(resp, MHD_HTTP_HEADER_CONTENT_TYPE,
                          "application/json");
  enum MHD_Result ret = websrv_queue_response(conn, status, resp);
  MHD_destroy_response(resp);
  return ret;
}


/* ------------------------------------------------------------------ *
 * Accounts endpoints.                                                  *
 * ------------------------------------------------------------------ */

static enum MHD_Result
accounts_endpoint(struct MHD_Connection *conn, const char *url) {
  if(!strcmp(url, "/api/accounts")) {
    char *body = accounts_list_json();
    if(!body) return MHD_NO;
    return serve_json_text(conn, MHD_HTTP_OK, body, strlen(body), 1);
  }

  if(!strcmp(url, "/api/accounts/content") ||
     !strcmp(url, "/api/accounts/candidates")) {
    const char *user = MHD_lookup_connection_value(conn,
                          MHD_GET_ARGUMENT_KIND, "user");
    if(!user || !*user) {
      static const char e[] = "{\"ok\":false,\"message\":\"missing user\"}";
      return serve_json_text(conn, MHD_HTTP_BAD_REQUEST, e, sizeof(e)-1, 0);
    }
    uint32_t uid = (uint32_t)strtoul(user, NULL, 0);
    if(!strcmp(url, "/api/accounts/content")) {
      char *content = content_user_json(uid);
      if(!content) return MHD_NO;
      size_t cap = strlen(content) + 32;
      char *body = malloc(cap);
      if(!body) { free(content); return MHD_NO; }
      snprintf(body, cap, "{\"ok\":true,\"content\":%s}", content);
      free(content);
      return serve_json_text(conn, MHD_HTTP_OK, body, strlen(body), 1);
    }
    char *found = content_candidates_json(uid);
    if(!found) return MHD_NO;
    /* content_candidates_json returns {"candidates":[...]}; splice ok:true. */
    size_t cap = strlen(found) + 32;
    char *body = malloc(cap);
    if(!body) { free(found); return MHD_NO; }
    snprintf(body, cap, "{\"ok\":true,%s", found[0] == '{' ? found + 1 : "}");
    free(found);
    return serve_json_text(conn, MHD_HTTP_OK, body, strlen(body), 1);
  }

  /* /api/accounts/<action>?user=<id>[&accountId=<hex>][&confirm=1] */
  if(!strncmp(url, "/api/accounts/", 14)) {
    const char *action = url + 14;
    const char *user = MHD_lookup_connection_value(conn,
                          MHD_GET_ARGUMENT_KIND, "user");
    if(!user || !*user) {
      static const char e[] = "{\"ok\":false,\"message\":\"missing user\"}";
      return serve_json_text(conn, MHD_HTTP_BAD_REQUEST, e, sizeof(e)-1, 0);
    }
    uint32_t uid = (uint32_t)strtoul(user, NULL, 0);
    const char *aid = MHD_lookup_connection_value(conn,
                          MHD_GET_ARGUMENT_KIND, "accountId");
    uint64_t custom_id = 0;
    if(aid && *aid)
      custom_id = (uint64_t)strtoull(aid, NULL, 0);
    const char *confirm = MHD_lookup_connection_value(conn,
                          MHD_GET_ARGUMENT_KIND, "confirm");
    char *body = accounts_action(action, uid, custom_id,
                                 confirm && !strcmp(confirm, "1"));
    if(!body) return MHD_NO;
    return serve_json_text(conn, MHD_HTTP_OK, body, strlen(body), 1);
  }

  static const char nf[] = "{\"ok\":false,\"message\":\"no such endpoint\"}";
  return serve_json_text(conn, MHD_HTTP_NOT_FOUND, nf, sizeof(nf)-1, 0);
}


/* ------------------------------------------------------------------ *
 * Connection dispatch.                                                 *
 * ------------------------------------------------------------------ */

static enum MHD_Result
websrv_on_request(void *cls, struct MHD_Connection *conn,
                  const char *url, const char *method,
                  const char *version, const char *upload_data,
                  size_t *upload_data_size, void **con_cls) {
  (void)cls; (void)version;
  conn_state_t *st = *con_cls;

  if(strcmp(method, MHD_HTTP_METHOD_GET) &&
     strcmp(method, MHD_HTTP_METHOD_POST) &&
     strcmp(method, MHD_HTTP_METHOD_HEAD)) {
    return MHD_NO;
  }

  if(!st) {
    st = *con_cls = calloc(1, sizeof(conn_state_t));
    return MHD_YES;
  }

  /* Avatar upload is a streaming raw-body POST. */
  if(!strcmp(method, MHD_HTTP_METHOD_POST)) {
    if(!strcmp("/api/avatar/upload", url)) {
      return avatar_upload_request(conn, upload_data, upload_data_size,
                                   &st->avatar_upload_state);
    }
    if(*upload_data_size) { *upload_data_size = 0; return MHD_YES; }
  }

  /* Static UI. */
  if(!strcmp(url, "/") || !url[0] || !strcmp(url, "/index.html")) {
    return serve_static(conn, index_html, index_html_size, "text/html");
  }

  /* Clean shutdown: flag the listen loop, respond, then the process exits
     via main() returning (runs the sceUserServiceTerminate destructor). */
  if(!strcmp(url, "/api/exit")) {
    atomic_store(&g_stop, 1);
    static const char b[] = "{\"ok\":true,\"message\":\"shutting down\"}";
    return serve_json_text(conn, MHD_HTTP_OK, b, sizeof(b) - 1, 0);
  }

  /* API. */
  if(!strncmp("/api/accounts", url, 13)) return accounts_endpoint(conn, url);
  if(!strncmp("/api/avatar", url, 11))   return avatar_request(conn, url);

  static const char nf[] = "{\"ok\":false,\"error\":\"not found\"}";
  return serve_json_text(conn, MHD_HTTP_NOT_FOUND, nf, sizeof(nf) - 1, 0);
}


static void
websrv_on_completed(void *cls, struct MHD_Connection *connection,
                    void **con_cls, enum MHD_RequestTerminationCode toe) {
  (void)cls; (void)connection; (void)toe;
  conn_state_t *st = *con_cls;
  if(!st) return;
  if(st->avatar_upload_state) avatar_upload_free(st->avatar_upload_state);
  free(st);
  *con_cls = NULL;
}


int
websrv_listen(unsigned short port) {
  struct MHD_Daemon *httpd;

  signal(SIGPIPE, SIG_IGN);

  httpd = MHD_start_daemon(
      MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
      port, NULL, NULL,
      &websrv_on_request, NULL,
      MHD_OPTION_CONNECTION_TIMEOUT, (unsigned int)30,
      MHD_OPTION_NOTIFY_COMPLETED, &websrv_on_completed, NULL,
      MHD_OPTION_END);

  if(!httpd) {
    fprintf(stderr, "websrv: MHD_start_daemon failed on port %u\n", port);
    return -1;
  }

  fprintf(stderr, "PS5 Account Tools: serving HTTP on port %u\n", port);

  /* Open the PS5 system browser to the UI on first launch. */
  {
    static int launched = 0;
    if(!launched) {
      char url[64];
      snprintf(url, sizeof(url), "http://127.0.0.1:%u", port);
      sceSystemServiceLaunchWebBrowser(url, 0);
      launched = 1;
    }
  }

  /* MHD serves on its own polling thread; idle here until an /api/exit
     request flags a stop, then tear the daemon down cleanly. */
  while(!atomic_load(&g_stop))
    usleep(250 * 1000);

  fprintf(stderr, "PS5 Account Tools: stopping — /api/exit requested\n");
  MHD_stop_daemon(httpd);
  return 0;
}
