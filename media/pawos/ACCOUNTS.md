# Several people on one PawOS PC

What it does, how it works inside, and how to test it.

## For the person at the PC

- **Control Panel > User Accounts** makes, renames and deletes accounts, sets passwords and pictures, and
  decides who is an administrator. A limited user sees only their own account there.
- **Start > Log Off > Switch User** goes back to the welcome screen. Programs stay open. The welcome screen
  shows "Signed in" under everybody who still has something open.
- **Files are private.** Documents, desktop and settings belong to the person, administrators can help out.
  "Keep other administrators out" in the accounts window closes the folder for them too.
  Shared Documents (All Users) stays open to everybody.
- **A limited account can't change the PC.** Not the system's files, programs, services or settings for everybody,
  not other accounts, and it can't make itself an administrator. Before this, it could do all of that.
- Turning off or restarting asks first when somebody else is still signed in.

## Inside

Windows starts a session of its own for everybody. Our win32k can't be loaded more than once, so everybody but
the first person gets a **window station** (WinSta1, WinSta2 and so on) in the same session.

| Part | Where |
|---|---|
| Who waits, who sits at the PC | `base/system/winlogon/seats.c`, `sas.c` |
| Switching, hot keys, screen and keyboard per person | `win32ss/user/ntuser/winsta.c` (`gSeatList`), `desktop.c`, `hotkey.c` |
| Reading the screen while somebody else is at the PC | `IntIsScreenOfSomebodyElse` in `winsta.c`, used in `gdi/ntgdi/bitblt.c` |
| Names of mutexes, events and so on per person | `seats.c` (`CreateSeatNames`), kernel32 `client/utils.c` |
| Private folders, protected system folders | `dll/win32/userenv/privacy.c` |
| Rules for registry keys (setting them did nothing before) | `CmpSetSecurityDescriptor` in `ntoskrnl/config/cmse.c` |
| Who may change accounts, the closed password store | `dll/win32/samsrv/access.c` |
| Who may install and change services | `ScmGetAllowedAccess` in `base/system/services/rpcserver.c` |
| Limited users change their own password, logons without extra rights | `dll/win32/lsasrv/authport.c`, `authpackage.c` |
| Windows, keys and messages of somebody else are out of reach | `IntIsWindowOfSomebodyElse` in `win32ss/user/ntuser/window.c`, `GetAsyncKeyState` |
| Network, icons and certificates for limited accounts (they had none) | `drivers/network/tcpip`, `dll/win32/wshtcpip`, `shell32/wine/shellpath.c`, `crypt32` |
| Welcome screen and lock screen | `dll/win32/msgina/welcome.cpp`, `gui.c` |
| The window | `dll/cpl/usrmgr/accounts.c` |
| Pictures of the accounts | `sdk/lib/pawui/userpic.c`, drawn by `media/pawos/art/accounts/make_pictures.py` |

Who is at the PC right now: the SID in `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon\Seat`,
value `ActiveUser` (empty on the welcome screen). Everybody may read and watch it, only the system and
administrators change it. A service that must treat people who are away differently compares that with the user
of its caller's token.

`privacy.c` works once per PC and once per profile, and remembers that under `ProfileList` (`PawProtected`,
`PawPrivate`). FAT32 has no permissions: files are not private there.

**Services:** a limited account may look at services and start installed ones, because sound, the installer and
network folders start theirs in the name of the person. It can't stop, change or install any. So a service must
check its own switch when it starts, and end if it is off.

## How to test it

Use a fresh install: accounts from an older build keep the old permissions. Make two accounts, one limited.

1. Switch both ways with a program open, also from the lock screen. The taskbar must come back complete.
2. As the limited one, try to open the other's folder, write to `C:\ReactOS`, change `HKLM`, add an account and
   change a password with a wrong old one. Everything must be refused, and say so.
3. Turn on "Keep other administrators out" and look at that folder as another administrator: access denied.
4. Make a password while signed in, then lock the PC: the lock screen must ask for it.

## Limits

- Everybody shares one session number. A program that asks for the session to tell people apart is fooled.
- Colors, mouse settings and the wallpaper exist once in win32k and are set again at each switch.
- Sound of a program goes on playing after a switch.
