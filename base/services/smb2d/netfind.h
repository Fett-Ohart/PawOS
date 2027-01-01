/*
 * PROJECT:     PawOS network files service
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Finds computers that share files on the home network
 */
#ifndef NETFIND_H
#define NETFIND_H

#include <stddef.h>

typedef struct {
    char name[64];          /* goes behind \\ */
    char address[16];
    char about[96];         /* what it calls itself, may be empty */
} net_server;

void net_init(void);
/* A name or an address, to an address. 0 = nobody by that name. */
int net_find_server(const char *name, char *address, size_t size);
/* Asks around for wait_ms and returns how many answered */
int net_list_servers(net_server *list, int max, int wait_ms);

#endif
