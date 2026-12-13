# Live 12.4.17 update

The files of `../update-12.4.17.sh`. That script updates an installation of Live 12.4.7 made
with `install.sh`, or one already updated to Live 12.4.16 with the earlier `update-12.4.16.sh`, to
Live 12.4.17.

- `shim/`: the shim made for Live 12.4.17, sources and the libraries built from them
  (`shim/build.sh`). It also still works with Live 12.4.16, 12.4.7 and 11.3.43.

## What you need

- An installation of Live 12.4.7 made with `install.sh`, or one updated to 12.4.16 with
  the earlier `update-12.4.16.sh`. Bring an installation from an older release up to date with
  `./install.sh --update` first.
- `update.swu`: the Push 3 2.4.17 update, next to `update-12.4.17.sh` (or `--swu FILE`).
  The 2.4.16 update is refused.
- The Push 3 update key. `install.sh` keeps it in the install folder (`.push3-update/`).
  An installation made before that has none: the script then asks for the recovery image
  `install.sh` used (`Push3-RecoveryImage-2.4.7.zip`). It reads the key from it once (a few
  minutes, about 12 GB free space for a while) and keeps it.
- e2fsprogs (`debugfs`), `openssl`, `unzip`, and about 9 GB free space in the install folder
  while it runs.

## Use

```
./update-12.4.17.sh                  # finds the installation, or asks
./update-12.4.17.sh ~/.local/share/ableton-live-12
./update-12.4.17.sh --rollback       # back to Live 12.4.7
```

Steps:
1. The script checks the update's signature with Ableton's public key, its version (2.4.17)
   and the checksum of its system image.
2. It unpacks Live from the system image.
3. It replaces in the installation `push3_opt/push3` (Live and its files), the FFmpeg, ICU
   and Theora libraries in `compat_lib`, and the shim.

What only the installation has stays: the launcher, cursors, lessons, the Core Library,
settings and licence. On its first start, Live 12.4.17 takes over the settings and the
licence of 12.4.7 or 12.4.16 itself. The files of Live 12.4.7 are kept in
`.update-12.4.17-backup/` for `--rollback`. On an installation updated to 12.4.16 before,
they are already in `.update-12.4.16-backup/`; that folder becomes `.update-12.4.17-backup/`
once the update is complete, and the 12.4.16 files are not kept. If the update stops before
then (an error, Ctrl+C), the installation is as it was before.

Run again on an updated installation, the script replaces only the shim (no update file
needed). `install.sh --update` does not update a 12.4.16 or 12.4.17 installation; it points
here.

The shim also has the fixes of the main shim, including the one for MIDI devices with gaps
in their port numbers and the one for samples dropped on Max for Live devices (tested on
12.4.16 and 12.4.17 with Granulator III: from the browser and from another program), Alt + scroll wheel
and touchpad pinch zoom, the theme's copy cursor while Ctrl is held over a clip, and the
Live-style menus and title bar colour (`LIVE_MENU_LOOK=0`, `LIVE_TITLE_COLOUR=0` turn them off),
menus that open next to what opened them and stay on the screen at fractional scales, with
all four frame lines (`LIVE_MENU_PLACEMENT=0`, `LIVE_MENU_EDGES=0`; Live's screen lookup is at
0x20473a0 in 12.4.16 and 12.4.17), and JACK channel counts from the start without `LIVE_JACK_OUTPUTS` /
`LIVE_JACK_INPUTS`. MP3 and M4A files in Max for Live devices (`LIVE_MAX_MP3=0` turns it off), Max objects' error messages
(`LIVE_MAX_ERRORS=0`) and the two-screen fix for menus and window height (the desktop's single work area is no
longer applied to the larger screen) work as in the main shim.

## What changed in the shim for 12.4.17

The shim recognises Live by the build ID of the program (`shim/livebuild.*`); 12.4.17 is
`6d5f246bd6d9dfaa28fbce76b086a022a1bb6d12`.

Live 12.4.17 is Live 12.4.16 built again with one function changed: VST3 plug-in creation
(12.4.16 `0x3dc24a0`, the function that logs "VST3: plugin class with id … could not be
found"). It no longer keeps a counted reference that 12.4.16 copied, and is 0x30 bytes
shorter. Everything else is the same code, with the build's version, commit and date.
The code after that function moved down by 0x30 bytes (from `0x3dc2ac0`), by 0x20 from
`0x69d8540` (where padding takes up the difference), and not at all from `0x69d94c0`.
The data did not move.

So the shim runs 12.4.17 on its 12.4.16 code path (`live1216()`), and moves the 12.4.16
code addresses it uses (`live1216Address()`, `liveAddress()`, `live12Pick()` in
`livebuild.h`). No fix uses an address inside the changed function. Each fix still checks
the bytes it changes before it changes them. Most addresses are below the moved code and
stay as they are; the ones that move are the VST3 run loop slots and the factory host
context, the plug-in close hook, and one of the three standalone patches. The recorded
Zoom goes into the `Live 12.4.17` settings folder.

The shim needs glibc 2.34 at most, so it loads on Ubuntu 22.04, Mint 21 and Debian 12
(glibc 2.35 and 2.36): `glibccompat.cpp` serves the shim's `fscanf` with glibc's older
version (built on glibc 2.38 or newer, it would ask for `__isoc23_fscanf@GLIBC_2.38`).

The FFmpeg, ICU and Theora libraries are the same as 12.4.16's, and the Core Library has
the same files. The AVX-512 emulator translates all of 12.4.17 (18,903 functions,
none failed).

Tested in Live 12.4.17, against 12.4.16 in the same test setup:
- all menus and the open dialog;
- a VST3 plug-in: editor, run loop, scale, closing from the window manager;
- a Max device at 125 %, during playback, and the trial box;
- the AVX-512 emulator in its AVX2 mode (`LIVE_AVX512EMU=1`): Live starts, VST3 editor;
- the update from 12.4.7 and from 12.4.16, a second run (shim only), `--rollback`, an update
  stopped with Ctrl+C, the refusals (2.4.16 update, unsigned, damaged or missing file), and
  uninstalling afterwards.

## What changed in the shim for 12.4.16 (12.4.17 has the same)

The shim recognises Live by the build ID of the program (`shim/livebuild.*`); 12.4.16 is
`f8383b8c5a117c66592fbb6040e4061c305a95b6`. The addresses of every fix were found again in
12.4.16, and each fix checks the bytes it changes before it changes them. Where Live's code
changed:

- **Driver types:** the rescan function has a larger frame (`audiodrivers.cpp`).
- **Splash Zoom:** the window-creation function has one more argument, which the splash
  wrapper passes on (`window.cpp`, `splashzoom.*`). The recorded Zoom goes into the
  `Live 12.4.16` settings folder.
- **Native menus:** menu entries dropped a field, so the shortcut modifiers moved
  (`nativemenu.cpp`).
- **Max views:** a view is hidden with a tail call to `XUnmapWindow`, so that call's return
  address counts as place-view too (`maxviews.cpp`).
- **Show in Folder:** the availability check starts differently (`showinfolder.cpp`).

Live 12.4.16 has its own OpenSSL 3.6.2 (12.4.7: 1.1.1h). The export hiding works on it
unchanged. The AVX-512 emulator translates all of 12.4.16 (18,903 functions, none failed).
The only instructions new to it are in OpenSSL's AVX-512 code, which OpenSSL never runs on
a CPU without AVX-512.
