/* PS5 Account Tools — a stripped PS5 payload.
 *
 * A single web-served account manager. Everything runs in-process; nothing
 * is spawned and nothing is embedded except the UI:
 *   - offline account activation (per local user)
 *   - NP fake sign-in / sign-out (per local user)
 *   - per-account account-id display (hex / Chiaki base64 / pxplay decimal)
 *   - profile avatar customization
 *
 * Privilege escalation and SceUserService init happen in sys_lite.c's
 * constructor before main() runs.
 */

#include <stdio.h>
#include <unistd.h>

#include <sys/syscall.h>

#include "websrv.h"


int
main(int argc, char **argv) {
  (void)argc; (void)argv;
  const unsigned short port = 6769;

  syscall(SYS_thr_set_name, -1, "account-tools.elf");
  puts("PS5 Account Tools — offline activation + NP sign-in + avatar");
  printf("web UI: http://<console-ip>:%u/\n", port);

  /* websrv_listen returns 0 on a clean /api/exit shutdown, or -1 if it
     couldn't start (e.g. port busy) — in which case back off and retry.
     Returning from main() runs the destructors (sceUserServiceTerminate). */
  while(websrv_listen(port) != 0)
    sleep(3);

  puts("PS5 Account Tools: exited cleanly");
  return 0;
}
