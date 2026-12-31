# What is on the backup disk

`X:\PawOS Backup\<name of the PC>` holds the days of one PC. Everything in it can be read with the key, on any computer:
all numbers are little-endian, all paths UTF-16, and only well-known building blocks are used (SHA-256, HMAC-SHA-256,
AES-256-GCM, zstd).

| Name | What it is |
| --- | --- |
| `keys-1.paw`, `keys-2.paw` | The key of the backup, twice. Locked with the 25 letters if there is a lock, readable if there isn't. Old keys are in it as long as packs still need them. |
| `data/NN/NNNNNNNN.paw` | Packs of about 32 MB, each with many pieces of files. |
| `days/<yyyymmdd-hhmmss>.paw` | One for each day (UTC): title, numbers, and the ids of the pieces that make up its list of files. |
| `index.paw` | Which piece is in which pack, only to be quick. If it is missing or doesn't fit, it is made again from the packs. |
| `in-use` | Empty. Held open while somebody works with the backup. |

## Pieces

Files are cut where their content says so (FastCDC), so a byte put into the middle of a big file moves only one or two
pieces. A piece is known by the SHA-256 of its content and is kept once, however many files and days use it. The list of
files is cut the same way: a day on which little changed costs little.

## Keys

- There is one main key for each backup, 32 random bytes. Every pack, day and index gets its own key from it and a random
  salt (HMAC-SHA-256), so no key and number is ever used twice.
- The code has 25 letters and digits, 125 random bits. Trying them all isn't possible, so nothing slow is needed on top.
- **New keys**: a new main key is made and written first, together with the old one. Then all packs, days and the index are
  written again under the new key, one after the other. When none needs the old key any more, it is dropped. A power cut in
  the middle does no harm, the rest is done the next time.

## When the power goes

- Every file is written as `.tmp`, flushed, **read back from the disk** and compared, and only then gets its name.
- A day is written last, after all its pieces. So a day that is there is whole.
- Nothing is deleted before what replaces it is on the disk.

`tests/run.sh` tries that on any Linux PC: it stops the writing at every single step, loses what wasn't flushed, breaks
bytes, fills the disk, and checks that every finished day still comes back.

The exact place of every number is written at the top of each part in `core/repo.c` and `core/list.c`.
