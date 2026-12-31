# Test this PC

A small program that finds out what PawOS knows about a real PC and writes it into one text file. Made for the first
installs on real hardware, so that whoever works on a driver gets the facts without guessing.

Start menu, Programs, *Test this PC*. On the live system it's on the desktop too.

- **It only looks.** Drives are opened for reading only. No graphics driver is started, no firmware method is called,
  nothing is stressed. The beep, the microphone and the controller test start with a button, never by themselves.
- **It sends nothing** and listens to nothing. The network check opens one connection to github.com and closes it again.
- **The file** goes to the root of the PawOS stick if PawOS runs from one or one with `pawos.log` is plugged in, else to
  the desktop. Name: `PawOS-test-DATE-TIME.txt`. Never to any other drive.

## What stays out

`hide.c` goes over every line, the start log included: the user's and the PC's name, folders of people, network and
Bluetooth addresses, serial numbers of USB things, Wi-Fi names, passwords, product keys, email addresses. They become
`(hidden)`. Drive, battery and screen serial numbers aren't read at all or are blanked. The test for it runs anywhere:

    cd tests && gcc -Wall -fsanitize=address,undefined -I.. hidetest.c ../hide.c -o /tmp/hidetest && /tmp/hidetest

The firmware tables in the file (DSDT, SSDT) belong to the PC's maker: fine to read, not for a public repository.

## How it's built

Every check is a process of its own (`pawtest /check NUMBER FILE`) with a time limit. If one crashes or hangs, the next
one goes on. Each heading is on the drive before its check starts, so after a freeze the last heading says who did it.
A new check is one function and one line in `g_Checks` (`main.c`); it ends with `Result(...)`, that's what the window shows.
In the file, `=> LOOK:` marks what needs a look.

| File | What |
|---|---|
| `parts.c` | parts and their resources, drivers, graphics cards with the bridges above them, USB, HID, controllers |
| `sound.c` | sound devices, both beeps, microphone loudness |
| `system.c` | processor, screen, network, drives, battery, firmware tables, start log |
