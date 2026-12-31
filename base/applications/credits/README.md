# Credits

`credits.exe` is the window behind the **Credits...** button in every "About" box. It names each open source
project inside PawOS, says what it does here, and shows its full license.

The program itself knows no project. It reads the text files that lie in `C:\ReactOS\credits`.

## Thanking another project

Bringing somebody's code into PawOS? Drop one file into `projects/` in the same pull request. Nothing else to change:
the build picks up every `.txt` file there (run `cmake .` once in a build folder that already exists).

```
Name: Zstandard
By: Meta Platforms and contributors
For: Fast packing, also for files on the drive.
Web: https://github.com/facebook/zstd
License: BSD 3-Clause

...the full text of the license, with the project's own copyright line...
```

- `For` is for people who aren't programmers: one short, plain sentence.
- Take the license text from the project itself, not from memory.
- The long GNU and Apache licenses are in `licenses/` once. Add the line `Text: GPL-2.0.txt` (or `GPL-3.0.txt`,
  `LGPL-2.1.txt`, `LGPL-3.0.txt`, `Apache-2.0.txt`) and write only the copyright lines below the empty line.
- Files are UTF-8.
- An entry that thanks somebody instead of naming a license can have a picture: `Picture: name.png`, with the file in
  `pictures/`. It stands where the license is for the others.
