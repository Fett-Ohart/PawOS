/*
 * The public keys that updates may be signed with, from: python3 media/pawos/update/make_update.py show KEY.pem
 *
 * Two of them: the one in use, and a spare that lies somewhere else and only comes out when the first one is lost or
 * stolen. The secret halves never go into this repository, a log, a chat or a shared folder.
 *
 * There is no key yet, so this PawOS believes no update at all. For tests: cmake -DPAWOS_UPDATE_TEST_KEY=<128 digits>
 */

#pragma once

/* { { 0x12, 0x34, ... } }, one line for each key */
#define PAWOS_UPDATE_KEYS
