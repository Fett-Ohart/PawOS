# What PawOS changed in libsmb2

libsmb2 is by Ronnie Sahlberg and others, LGPL-2.1 (LICENCE-LGPL-2.1.txt). Changes in upstream's own files are
marked `PawOS:` in the code. Tests: `base/services/smb2d/tests/run_smbfs_test.sh all`, on Linux against Samba.

**Safer**
- The client believed unsigned answers in a signed session and readable ones in an encrypted session. Now they end the
  connection (`socket.c`).
- With a password given, a guest session or an unsigned last sign-in answer is refused (`libsmb2.c`): it means nobody
  proved to be the real server.
- `smb2_set_seal_if_possible()`: encrypt whenever the server can. `smb2_get_session_state()` tells what was agreed.
- `smb2_check_negotiation_async()` (`libsmb2.c`): with SMB 3.0.2 and older, checks that nobody in between crossed out the
  newer versions.
- The number once used for encryption is a counter, not a random number (`smb3-seal.c`).
- `random()` comes from the system's random numbers (`rx-posix-stubs.c`), also for the client's id.

**Bugs**
- The cipher of an SMB 3.1.1 server was read from the wrong place and always looked like AES-128-CCM. Servers that only
  know AES-256 hung up on us (`smb2-cmd-negotiate.c`).
- Passthrough: "set info" wrote its length into the data instead of the header; "query info" unpacked the classes it
  knew. Both now pass the bytes on (`smb2-cmd-set-info.c`, `smb2-cmd-query-info.c`).
- Guests signed the tree connect with a key the server doesn't have (`pdu.c`).
- `sync.c` no longer writes a log to `C:\`.

**Faster**
- `aes-fast.c`: AES with the processor's own instructions, with plain C where there are none.

**Still missing**
- AES-GCM and AES-256.
