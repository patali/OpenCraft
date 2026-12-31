# OpenCraft on Windows

This document tells how the build for Windows is made, where it is different from the
build for macOS, and what it cannot do. The build is experimental. Blood itself is
experimental on Windows: see the document `docs/windows-bootstrap.md` of the Blood
repository.

## What is in the repository

| File | Job |
|---|---|
| `pkg/hid/src/hid_windows.c` | The HID transport and the clocks |
| `pkg/stream/src/stream_windows.c` | The serial ports and the TCP connections of a device on a stream |
| `pkg/sys/src/sys_windows.c` | Keys, mouse, sound, applications, dialogs, and the icon in the notification area |
| `pkg/text/src/text_windows.c` | The text of a key face |
| `pkg/app/windows/OpenCraft.ico` | The icon of the program file |
| `packaging/windows/opencraft.nsi` | The installer, for NSIS 3 |
| `scripts/package-windows.ps1` | Builds the program and makes the installer |
| `.github/workflows/windows.yml` | Builds, tests, and makes the installer on a Windows runner |

Each C file has the same functions and the same results as its file for macOS. The Blood
code calls them through the same `extern service`.

## Build the installer

Do these steps on a computer with 64-bit Windows 10 or Windows 11.

1. Install Clang with `lld-link`, and the Visual Studio Build Tools with the C++ desktop
   workload and a Windows SDK.
2. Install the version of Blood that `workspace.blood` pins. The procedure is in the document
   `docs/windows-bootstrap.md` of the Blood repository.
3. Install NSIS 3.
4. Get the repository with LF line ends and with no links:

   ```powershell
   git clone -c core.autocrlf=false -c core.eol=lf -c core.symlinks=false <address>
   ```

5. Run the script from the root of the repository:

   ```powershell
   scripts\package-windows.ps1
   ```

The installer is `target\windows\OpenCraft-<version>-windows-x64-setup.exe`. It has no
signature, thus Windows SmartScreen shows a warning when a user starts it.

## What the installer does

- It installs for one user, with no administrator rights, in
  `%LOCALAPPDATA%\Programs\OpenCraft`.
- It adds a shortcut to the Start menu and an entry to the list of installed applications.
- Its uninstaller removes the program, the shortcut, and the start at login. It does not
  remove the profiles.

## Where the data is

| Data | Place |
|---|---|
| Profiles | `%APPDATA%\OpenCraft\profiles` |
| Settings and the lock file | `%APPDATA%\OpenCraft` |
| Assets | The directory `assets` in the directory of `opencraft.exe` |
| Start at login | The value `OpenCraft` of the key `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` |

The environment variables `OPENCRAFT_PROFILES_DIR` and `OPENCRAFT_ASSETS_DIR` change the
first and the third place, as on macOS.

## Differences from macOS

### Hotkeys

A profile has the names of the keys of macOS. On Windows:

| Name in a profile | Key on Windows |
|---|---|
| `ctrl` | Ctrl |
| `alt` | Alt |
| `shift` | Shift |
| `cmd` | The Windows key |
| `fn` | No key. OpenCraft ignores it. |

A hotkey of a profile for macOS, such as `cmd+c`, thus sends the Windows key and C. Change
it to `ctrl+c` for Windows.

Windows does not let a program send keys to a window of a program with higher rights, such
as a program that runs as administrator.

### System functions

The actions keep their names. Each one does the nearest function of Windows.

| Action | On Windows |
|---|---|
| Mission Control | Task View |
| Launchpad | The Start menu |
| Screenshot | The snipping tool (Windows key, Shift, and S) |
| Screen saver | The screen saver, if Windows has one set |
| Sleep | Sleep |
| Lock screen | Lock |
| Show desktop | Show desktop |

### Applications

- **Open application** accepts the path of a program file, a name that Windows knows (such
  as `notepad`), or the name of a shortcut of the Start menu (such as `Google Chrome`).
  The application picker lists the shortcuts of the Start menu.
- **Quit application** accepts the name of the program file with or without `.exe`, its full
  path, or its description (such as `Google Chrome`).
- **Shell command** runs with `cmd.exe /c`, with no window.
- The identity of an application for a link from an application to a profile is the name of
  its program file in lower case with no `.exe`, such as `chrome`. It stands in the place of
  the bundle identifier of macOS.

### The menu bar item

Windows has an icon in the notification area in its place. A click opens the window. A click
with the right button shows the menu.

### Device on a serial port

OpenCraft finds the serial port of a device by a text in the names of the port. It looks in
the name that Windows shows, in the identity of the device, and in the identity of its
parent. A USB device with more than one function has its serial number in the identity of
the parent.

OpenCraft sets the DTR line and does not set the RTS line. The comment in
`oc_stream_open_serial` gives the cause.

## Limits

- **No Unix sockets.** The standard library of Blood has none on Windows. Thus these parts
  do not operate: the control socket with `opencraft ctl` and the tools for an agent, the
  keys from a program, and the socket of a display that a device draws by itself.
- **Text with one colour.** The text of a key face comes from GDI. An emoji has the colour
  of the label.
- **Sound output device.** A sound always plays on the default device.
- **Console.** `opencraft.exe` is a window application. A command such as
  `opencraft --version` shows its text only when the output goes to a file or to a pipe.
- **Starter profiles.** The starter profiles and the ready-made profiles are those for
  macOS.
- **Tests.** Some tests cannot pass on Windows: those that use a Unix socket, a
  pseudo-terminal as a serial port, or a device file of a POSIX system, and the test for an
  emoji with colours. `packaging/windows/tests-not-on-windows.txt` lists them. The workflow
  **Windows** stops for a failure of each other test.
