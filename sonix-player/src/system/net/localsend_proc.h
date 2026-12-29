// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SONIX_LOCALSEND_PROC_H
#define SONIX_LOCALSEND_PROC_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct {
 char state[32], session[64], pin[16], sender[192];
 uint64_t received,total;
} localsend_status_t;
bool localsend_available(void);
bool localsend_memory_ok(void);
bool localsend_running(void);
bool localsend_start(const char *root,const char *dest,const char *ip,bool pin);
void localsend_stop(void);
bool localsend_status(localsend_status_t *status);
bool localsend_decide(const char *session,bool accept);
#endif
