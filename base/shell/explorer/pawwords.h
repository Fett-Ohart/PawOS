/*
 * PROJECT:     PawOS Explorer
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Everyday words for the search in the Start menu
 * COPYRIGHT:   Copyright 2026 Rune Paw
 *
 * Programs, settings and places are always found by their name. These are the other words people type for them, and the
 * names of their files. A new program on the Start menu or a new button in the Control Panel works without a line here.
 */

#pragma once

struct PAWWORDS
{
    LPCWSTR Key;
    LPCWSTR Words;
};

/* By the name of the shortcut in the Start menu's folders */
static const PAWWORDS s_ProgramWords[] =
{
    { L"Applications Manager", L"rapps apps install uninstall software store download programs" },
    { L"Backup", L"pawbackup restore earlier day save copy" },
    { L"Calculator", L"calc math sum" },
    { L"Character Map", L"charmap symbols special letters" },
    { L"Command Prompt", L"cmd terminal console dos shell" },
    { L"Device Manager", L"devmgmt.msc drivers hardware devices" },
    { L"Disk Defragmenter", L"dfrgui defrag optimize trim ssd" },
    { L"Event Viewer", L"eventvwr.msc logs errors crash" },
    { L"File Explorer", L"windows files folders" },
    { L"Internet Explorer", L"iexplore web browser firefox" },
    { L"Internet Browser", L"iexplore web explorer firefox" },
    { L"Magnify", L"magnifier zoom bigger" },
    { L"Notepad", L"text editor txt" },
    { L"On-Screen Keyboard", L"osk touch typing" },
    { L"Overpaw", L"graphics card gpu fps fan temperature radeon geforce nvidia amd intel" },
    { L"Paint", L"mspaint draw picture" },
    { L"Pawparazzi", L"pawsnap screenshot snipping capture record screen video" },
    { L"PawOS Update", L"pawupdate windows updates upgrade new version" },
    { L"Phone Photos", L"phonepics iphone android camera pictures" },
    { L"Player", L"pawplay music songs video movie media" },
    { L"ReactX Diagnostic", L"dxdiag directx" },
    { L"Read Aloud", L"narrator voice speak" },
    { L"Reader", L"pawread pdf document" },
    { L"Registry Editor", L"regedit" },
    { L"Remote Desktop Connection", L"mstsc rdp" },
    { L"Scan", L"scanner paper" },
    { L"Scheduled Tasks", L"task scheduler taskschd" },
    { L"Service Manager", L"services.msc servman background" },
    { L"System Configuration", L"msconfig startup" },
    { L"Task Manager", L"taskmgr processes running cpu memory end frozen" },
    { L"Volume Control", L"sndvol32 mixer sound louder quieter mute" },
    { L"WineMine", L"minesweeper mines" },
    { L"Wireless Networks", L"wlanui wifi wi-fi internet" },
    { L"WordPad", L"write word document letter" },
};

/* By the file of the button in the Control Panel, the start of its number, or | and the start of its name */
static const PAWWORDS s_SettingWords[] =
{
    { L"access.cpl", L"ease accessible magnifier zoom contrast sticky keys blind deaf" },
    { L"appwiz.cpl", L"uninstall delete software apps features" },
    { L"bthprops.cpl", L"wireless pair headphones" },
    { L"desk.cpl", L"screen monitor desktop settings brightness night light" },
    { L"graphics.cpl", L"overpaw card gpu video radeon geforce nvidia amd intel driver" },
    { L"hdwwiz.cpl", L"new device driver" },
    { L"hotplug.cpl", L"eject usb stick unplug" },
    { L"inetcpl.cpl", L"browser web proxy home page history" },
    { L"input.cpl", L"keyboard layout typing" },
    { L"intl.cpl", L"keyboard layout country currency numbers format" },
    { L"joy.cpl", L"gamepad joystick xbox playstation" },
    { L"mmsys.cpl", L"volume speakers headphones microphone surround beep" },
    { L"ncpa.cpl", L"internet ethernet wifi wi-fi adapter ip" },
    { L"guard.cpl", L"virus antivirus firewall security safe scan malware defender" },
    { L"powercfg.cpl", L"battery sleep hibernate lid energy saver" },
    { L"sysdm.cpl", L"about computer name memory ram processor version environment variables" },
    { L"telephon.cpl", L"dialing" },
    { L"timedate.cpl", L"clock hour calendar zone daylight" },
    { L"usrmgr.cpl", L"login log on sign in password family people" },
    { L"|Mouse", L"cursor pointer click scroll wheel touchpad main.cpl" },
    { L"|Keyboard", L"typing keys repeat main.cpl" },
    { L"{7007ACC7", L"internet ethernet wifi wi-fi adapter ip ncpa.cpl" },     /* Network Connections */
    { L"{2227A280", L"print scanner fax" },                                             /* Printers */
    { L"{D20EA4E1", L"letters typeface" },                                              /* Fonts */
    { L"{6DFD7C5C", L"hidden files extensions" },                                       /* Folder Options */
    { L"{D6277990", L"task scheduler" },                                                /* Scheduled Tasks */
};

/* By the text of the place on the right */
static const struct
{
    INT Csidl;
    LPCWSTR Words;
} s_PlaceWords[] =
{
    { CSIDL_PERSONAL, L"files" },
    { CSIDL_MYPICTURES, L"photos images" },
    { CSIDL_MYMUSIC, L"songs" },
    { CSIDL_DRIVES, L"this pc drives" },
    { CSIDL_CONTROLS, L"settings options" },
};

/* What is neither on the menu nor a button in the Control Panel */
static const struct
{
    UINT Name;
    LPCWSTR File, Params;
    LPCWSTR Needs;          /* the file in system32 it comes from, which also has the icon */
    LPCWSTR Words;
} s_Tools[] =
{
    { IDS_PAWFIND_DISKS, L"drives.exe", NULL, L"drives.exe", L"diskmgmt.msc partition format drives letter storage volume ssd hard" },
    { IDS_PAWFIND_CLEANUP, L"cleanmgr.exe", NULL, L"cleanmgr.exe", L"free space delete temporary junk full" },
    { IDS_PAWFIND_SCREEN, L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,3", L"desk.cpl", L"display monitor size scale hz refresh rate text bigger letters" },
    { IDS_PAWFIND_WALLPAPER, L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,0", L"desk.cpl", L"desktop background picture" },
    { IDS_PAWFIND_SAVER, L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,1", L"desk.cpl", L"screensaver lock" },
    { IDS_PAWFIND_THEME, L"rundll32.exe", L"shell32.dll,Control_RunDLL desk.cpl,,2", L"desk.cpl", L"appearance looks dark mode light style colors" },
};
