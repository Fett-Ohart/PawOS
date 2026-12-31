<p align="center">
  <img src="../media/pawos/readme/banner.webp" width="100%" alt="PawOS starting up: stars gather into a glowing paw, by Rune Paw">
</p>

<h3 align="center">Miss Windows XP? So did we.</h3>

<p align="center">
  A free, open source desktop in the spirit of the XP days, as if it had never stopped growing.<br>
  Made by <b>Rune Paw</b>, built on <a href="https://reactos.org/">ReactOS</a>.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/version-0.1-2ec4b6" alt="Version 0.1">
  <img src="https://img.shields.io/badge/status-early_experiment-e0569b" alt="Status: early experiment">
  <a href="../COPYING"><img src="https://img.shields.io/badge/license-GPL_2.0-4a3282" alt="License: GPL 2.0"></a>
</p>

---

> [!WARNING]
> **PawOS is an early experiment. Please don't put it on a real computer yet.**
> So far it has only been tested in virtual machines (a pretend computer inside your real one).
> It will crash, and it could damage the files on a disk you give it.

## What is PawOS?

PawOS is a whole operating system, not a skin and not Linux in a costume. It aims to run Windows programs by itself,
and to feel the way a computer used to: a Start button, a desktop that's yours, and nothing nagging you.

Underneath is ReactOS, which has been rebuilding a Windows-compatible system from scratch, in the open, since the 1990s.
On top of that we're adding our own look, a push toward 64-bit, and drivers borrowed from Linux.

| | |
|:---:|:---:|
| ![The PawOS desktop with its two column Start menu open](../media/pawos/readme/desktop.png) | ![Typing in the Start menu finds programs](../media/pawos/readme/start-menu-search.png) |
| The desktop and Start menu | Start typing to find a program |

<p align="center"><sub>Real screenshots from a virtual machine.</sub></p>

## Where we are

**Works today, in a virtual machine**

- The 64-bit desktop starts from a live CD
- Our own look, called Moon Glass: dark theme, redrawn icons, wallpapers and the starting animation up top
- A two column Start menu with search (the classic menu is still there if you prefer it)
- The 64-bit version of Notepad++ opens and takes typing, in a test build ([picture](../media/pawos/readme/notepad-plus-plus.png))

**On the workbench, not in the main code yet**

- 32-bit programs on the 64-bit system
- Using more than one processor core
- The "brain graft": running Linux's own drivers, unchanged, inside PawOS. A network driver and a simple graphics
  driver already work in a virtual machine
- System sounds
- A firewall and protection against malware

**Plans, nothing to try yet**

- AMD graphics cards through the graft, and modern games after that
- Backup and restore you can count on
- Installing on a real computer. Installing hasn't been tested at all so far

## Can I download it?

Not yet. There's no public release. When there is one, it will appear under
[Releases](https://github.com/Fett-Ohart/PawOS/releases) here, and nowhere else.
The downloads on the ReactOS website are ReactOS, not PawOS.

<details>
<summary><b>For programmers: building it yourself</b></summary>

<br>

You need the ReactOS build tools, see [Build Environment](https://reactos.org/wiki/Build_Environment).
We build the 64-bit version with GCC. With the tools on your path:

```sh
cmake -S . -B ../pawos-build -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE:FILEPATH=toolchain-gcc.cmake \
  -DARCH:STRING=amd64 -DCMAKE_BUILD_TYPE=Debug \
  -DDLL_EXPORT_VERSION=0xA00
ninja -C ../pawos-build bootcd
```

That makes `bootcd.iso`, to start in a virtual machine such as QEMU. `DLL_EXPORT_VERSION=0xA00` switches on newer
Windows functions that are hidden by default. Notepad++ needs them. The 32-bit version of PawOS hasn't been tested.

How our look is made, and how to change it: [media/pawos](../media/pawos/README.md).
ReactOS's guide to the rest: [Building ReactOS](https://reactos.org/wiki/Building_ReactOS).

</details>

## Found a bug?

Please **don't report PawOS bugs to ReactOS**. We've changed things, so it may well be our fault and not theirs.
Tell us in [Issues](https://github.com/Fett-Ohart/PawOS/issues) instead. [Helping with PawOS](CONTRIBUTING.md) says what to write.

## Thank you

PawOS stands on other people's work:

- **[ReactOS](https://reactos.org/)**: the system PawOS is made from, by the ReactOS team and contributors since 1996.
  Their names are in [CREDITS](../CREDITS), and their own introduction is in [README.md](../README.md).
  If you'd like to give money to something here, [give it to them](https://reactos.org/donate/).
- **[Wine](https://www.winehq.org/)**: many of the Windows-compatible parts in ReactOS come from Wine.
- **[Linux](https://www.kernel.org/)**: the drivers in the brain graft.
- **[Kreijstal's ReactOS fork](https://github.com/Kreijstal/reactos)**, which builds on work by Marcin Jabłoński:
  our starting point for 32-bit programs and multiple cores.
- **Lautus**, the ReactOS theme by Pisarz that ours grew from, and the **Nunito** typeface (SIL Open Font License).

PawOS is written with a lot of help from Claude, Anthropic's AI.

## License

PawOS is free software under the [GNU GPL 2.0](../COPYING), like ReactOS. Some parts have their own licenses, noted
beside them.

<sub>PawOS is a separate project. It isn't made or endorsed by the ReactOS project, and it has no connection to Microsoft.
Windows and Windows XP are trademarks of Microsoft. PawOS contains no Microsoft code that we know of, and we don't accept any.</sub>
