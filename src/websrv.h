/* PS5 Account Tools — lean web server API.
 *
 * Standalone replacement for elf-arsenal's src/websrv.h. The account-tools
 * build serves a single page plus the accounts/avatar JSON API and shuts down
 * on GET /api/exit, so the pause/kill-previous-instance machinery is dropped.
 */

#pragma once

#include <microhttpd.h>

/* Queue a response with the shared CORS header applied. */
enum MHD_Result websrv_queue_response(struct MHD_Connection *conn,
                                      unsigned int status,
                                      struct MHD_Response *resp);

/* Serve on the given port until /api/exit is requested. Returns 0 on a clean
   shutdown, -1 if the daemon could not start (e.g. port busy). */
int websrv_listen(unsigned short port);
