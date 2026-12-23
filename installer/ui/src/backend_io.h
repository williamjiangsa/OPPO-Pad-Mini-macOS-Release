/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef OPD_INSTALLER_UI_BACKEND_IO_H
#define OPD_INSTALLER_UI_BACKEND_IO_H

#include <stdbool.h>

/* Spawn `cmd` via /bin/sh -c and talk to it over pipes. */
int backend_io_start_cmd(const char *cmd);

/* Use the process stdin/stdout as the backend channel (non-headless). */
int backend_io_start_stdio(void);

void backend_io_send_line(const char *json);
/* Pop one queued backend→UI line. Caller frees. Returns NULL if empty. */
char *backend_io_pop(void);
bool backend_io_alive(void);
void backend_io_stop(void);

#endif
