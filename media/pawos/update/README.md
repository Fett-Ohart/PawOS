# The newest version

`latest.txt` is what PawOS reads, from the `master` branch on GitHub, when somebody looks for updates (`base/applications/pawkit/update.cpp`). **What is in it on `master` is public and shown to users at once.** So change it last, after the new version can be downloaded.

- `Version:` numbers with dots. It only counts as new if it is higher than `PAWOS_VERSION_STR` in `sdk/include/reactos/buildno.h.cmake` of the PawOS that looks, so raise both.
- `Date:` year-month-day.
- `Page:` where to get it. Has to start with `https://github.com/Fett-Ohart/PawOS`, anything else is ignored.
- An empty line, then what's new, in plain words. UTF-8, and no more than 16 KB for the whole file.
