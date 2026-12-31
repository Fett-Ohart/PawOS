# Random numbers in PawOS

Passwords, keys and secure web pages all need numbers that nobody can guess. ReactOS made them from the clock, which can
be guessed. PawOS makes them here, in `rng.c`, and `RtlGenRandom` (advapi32) and everything built on it use them.

- **The generator** is Mbed TLS's CTR_DRBG (AES-256, NIST SP 800-90A), compiled unchanged from `dll/3rdparty/mbedtls`.
  `rng_config.h` picks the three files it needs. No home-made cryptography.
- **The starting material** is a mix, hashed with SHA-512: the processor's own generator if it has one, tiny timing
  differences, counters of the running system, and a seed the last start left in `HKLM\SYSTEM\RNG` (only the system can
  read it, and it is replaced at every start).
- **Freshening up:** new material is stirred in after 1 second, then 2, 4 and so on up to every 5 minutes.
- **If something is wrong,** the call fails and the buffer is cleared. It never falls back to weak numbers.

Not done yet: collecting from disk, keyboard and network activity. On a PC without a processor generator, the very first
start therefore relies on timing alone. A TPM chip could be another source later.
