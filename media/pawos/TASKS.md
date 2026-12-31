# Scheduled Tasks

"Every Friday at six, make the backup." The computer runs programs by itself, at times you pick. It's where Windows XP
had it: **Start, Control Panel, Scheduled Tasks**, and in the Start menu under Accessories, System Tools.

Click **Add Scheduled Task**, pick a program, say how often, done. A right click runs a task now, stops it, renames or
deletes it. Properties has the three pages from XP: Task, Schedule, Settings.

## What a task can do

- **When:** once, daily, weekly, monthly (on the 15th, or on the last Friday), when the PC starts, when you sign in, when
  nobody has used the PC for a while. It can repeat every few minutes for a time you choose.
- **As whom:** as you, while you're signed in. That needs no password. If it should also run while nobody is signed in,
  PawOS asks for the password, keeps it locked away with the system's secrets, and never shows it again.
- **What if:** the PC was off at that time (run it later or skip it), it runs too long (stop it), the laptop is on battery.
- **Off switch:** Advanced, Stop Using Task Scheduler. Nothing runs by itself from then on, until you turn it on again.
- **The diary** of what ran: Advanced, View Log (`SchedLgU.Txt` in the Windows folder).

Only administrators see everybody's tasks. Others see and change their own, and can't set up tasks that run as somebody
else.

## Programs use it too

Updaters set up their checks through it. Before, that part was missing and such installers complained or gave up.

| What programs use | Where |
|---|---|
| Task Scheduler 2.0 (`Schedule.Service`, `taskschd.dll`), also from scripts | `dll/win32/taskschd` |
| The old one from XP (`mstask.dll`) | `dll/win32/mstask` |
| The command `schtasks` | `base/applications/cmdutils/schtasks` |
| The command `at` | `base/applications/cmdutils/at` |

All of them talk to one service and see the same tasks, and so does the window.

## Where things are

| Part | Folder |
|---|---|
| The window | `base/applications/schedtasks` |
| The service that runs tasks | `base/services/schedsvc` |
| Reading and writing tasks, working out times | `sdk/lib/pawtasks`, `sdk/include/reactos/pawtasks.h` |
| Asking the service | `sdk/lib/pawtasks/client.c`, `sdk/include/reactos/pawtaskc.h` |

A task is an XML text in the format that Windows has used since Vista (Microsoft documents it as MS-TSCH). The service
keeps it in the registry, `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Schedule\TaskCache\Tree`, where only the
system can write, and puts a copy to read into `system32\Tasks`. PawOS changes only what it knows and leaves the rest of
the text alone, so nothing that a program wrote gets lost.

## Not there yet

- Tasks that wait for something in the **event log**, or for **locking and unlocking** the PC, can be set up but don't
  start. The window says so.
- Actions other than starting a program (a part of a program by its number, an email, a message) are kept, but don't run.
- Waking a sleeping PC for a task.
- Tasks on another PC in the network.
- `.job` files from Windows XP aren't read.
- A task's own list of permissions isn't kept. Who may see and change it goes by the rule above, which is stricter.
