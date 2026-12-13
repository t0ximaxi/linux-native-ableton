# Native Ableton Live on Linux
![Project in Live](LiveDemo.png)

<br>

This project brings you the Linux build of Ableton Live 12 that ships inside the Push 3 recovery image as a normal desktop app. With some custom shims it transforms it into a fully functional Live 12, but running natively on Linux. The content the image lacks (Core Library, lessons, stem models, cursors, icon) comes from the Windows Suite installer.

The repository contains none of Ableton's files. Live is not modified on disk; a small launcher starts Live with a shim library preloaded, and adjusts some of its functions in memory for intended behaviour.

Ableton Live and Push are trademarks of Ableton AG. This project is **not affiliated with, endorsed by, or supported by Ableton AG**. Licensing is not touched: Live starts unauthorized, and you authorize it with your own Ableton account as usual.

<br>

You can join the Discord server for discussions (our project is in channel #native)
<br>

[![Join our Discord](https://dcbadge.limes.pink/api/server/aUf46aSE39)](https://discord.gg/aUf46aSE39)

<br>

## New in the last update

**Live 11**
- The installer now also sets up **Live 11.3.43** (from the Push 3 recovery image 1.2.23 and the Live 11.3.43 Suite installer), side by side with Live 12. Each version has its own install folder, menu entry and launcher. Live 12 stays the default.
- One shim serves both versions: it recognises the Live build and uses that build's addresses. A fix not ported to Live 11 stays off there.
- On Live 11: its own menu bar styled like Live 12's, window size and zoom, pointer and cursor fixes, VST3 plug-ins with editor windows, and JACK.
- Live 11's installer is a WiX bundle and needs `cabextract` and `python3`.

**CPUs without AVX-512**
- On CPUs with AVX2 but without AVX-512 (Intel Core 4th gen and newer, AMD Ryzen 1000 and newer), Live runs through the bundled AVX-512 emulator (`shim/libavx512emu.so`). It translates Live's AVX-512 instructions to AVX2 in memory, so Live's files stay unchanged. Expect somewhat more CPU use (about 14 % on the Live 12 demo Set).
- CPUs with only part of the AVX-512 Live needs (Intel Skylake-X, Cascade Lake, Cooper Lake, Xeon W) use the emulator too. Live is shown no AVX-512 there, and all of its AVX-512 code is translated at start (about 3 s longer start).
- The installer checks the CPU and picks the version. `--cpu avx512` or `--cpu avx2` chooses it yourself; `LIVE_AVX512EMU=0` turns the emulator off and `=1` forces it on.

**Installer**
- No options needed: it asks for the Live version (12 or 11), a normal or portable installation, and the install folder. Each has a default you take with Enter. It shows your choices before it starts.
- **Portable version**: program, settings, licence and libraries all in one folder that you can move or copy, also to another computer.
- It refuses a folder with other files in it, your home folder and system folders, and it does not mix the two Live versions in one folder.
- The uninstaller deletes only what the installer put there. Uninstallers from older installers deleted everything in the install folder: run `install.sh` again before you uninstall to get the new one.
- `.auz` offline authorization files open in Live.

**Audio**
- Settings > Audio > Driver Type offers **PipeWire** (default, shares the sound card with the desktop), **ALSA** (exclusive use of the card, lowest latency) and **JACK**. Each type keeps its own devices.
- Fixed: System Default failing when the desktop has no default input; a mono microphone making Live's output mono.
- New variables: `LIVE_AUDIO_THREADS`, `LIVE_ALSA_PERIODS`, `LIVE_ALSA_MINRING`, `LIVE_JACK_CONNECT`, `LIVE_JACK_INPUTS`, `LIVE_JACK_OUTPUTS`, `LIVE_AUDIO_DRIVERS=0`.
- `LIVE_JACK_OUTPUTS` / `LIVE_JACK_INPUTS` count from the start: a card with more than 2 channels (e.g. RME RayDAT) shows them all without switching the driver type away and back.

**Push, Max for Live, themes**
- Push 2 and Push 3 run through the Push 3 companion program, as on a standalone Push 3. The installer offers a udev rule for USB access. Not tested here (no Push hardware).
- Max for Live device interfaces are hidden in Clip view and over a collapsed detail area, and placed and scaled correctly at desktop scales other than 100 %. `LIVE_MAX_VIEWS=0` turns this off.
- Your own themes: put `.ask` files into `~/.local/share/Ableton/Themes/Live 12/` (Live 11: `Themes/Live 11/`) and restart Live.
- MP3 and M4A (AAC, HE-AAC, ALAC) files load into Max for Live devices and Max objects (Granulator III, `buffer~`, `polybuffer~`, `sfplay~`), decoded with Live's own FFmpeg. `LIVE_MAX_MP3=0` turns it off.
- A Max object that reports an error (for example `sfplay~` with a file it cannot open) no longer crashes Live; the message goes to the Max window. `LIVE_MAX_ERRORS=0` turns it off.

**Fixes**
- Instruments, Audio Effects, MIDI Effects, Modulators and Max for Live were empty in the browser with the default install folder (Live skips paths with a hidden folder such as `.local`).
- Live's display stood still while a file dialog was open.
- After a crash, Live could start as a second instance ("Can't access file database", no New Folder or Delete in the browser).
- Export Audio of many or long tracks failed with "No space left on device": its temporary files now go to `~/.cache/Ableton/Temp` on disk instead of RAM (`LIVE_TEMP_DIR` chooses another folder).
- Live crashed at start when `XDG_CONFIG_HOME`, `XDG_DATA_HOME` or `XDG_CACHE_HOME` was set but empty.
- The portable version keeps its data in its own folder, also when `XDG_*_HOME` variables are set in your session.
- With two screens of different sizes (a laptop and a larger monitor), drop-down menus low on the larger screen opened as a small empty box or not at all, and the window could not be dragged taller than the smaller screen. Tested on Cinnamon, GNOME (X11 and Wayland) and KDE Plasma (Wayland), at 100 % and 125 %.

<br>

## Requirements
- An x86-64 PC with PipeWire, and glibc 2.35 or newer (Ubuntu 22.04, Mint 21, Debian 12, Fedora 36 or newer).
- An X11 session or Xwayland. Every mainstream desktop has one; Live runs as an X11 program.
- About 25 GB of free space while installing, and about 7 GB after (4.5 GB program, 2.1 GB Core Library).

<br>

### Install the tools the installer needs with one command:

| Distribution | Command |
|---|---|
| Arch, Manjaro, EndeavourOS, CachyOS | `sudo pacman -S --needed unzip e2fsprogs cabextract python pipewire-alsa` |
| Debian 12+, Ubuntu 22.04+, Mint 21+ | `sudo apt install unzip e2fsprogs cabextract python3 pipewire-alsa` |
| Fedora | `sudo dnf install unzip e2fsprogs cabextract python3 pipewire-alsa` |
| openSUSE | `sudo zypper install unzip e2fsprogs cabextract python3 pipewire-alsa` |

The commands cover Live 12 and Live 11 (`cabextract` and `python3` are only for Live 11's installer). You do not need to install `innoextract`. The installer brings its own (see [innoextract](#innoextract)).

<br>

## Install
1. Create a new folder.
2. Clone this repository into a folder.

   ```sh
   git clone https://github.com/velkajelka/linux-native-ableton.git
   cd linux-native-ableton
   ```

   Or without git:

   ```sh
   curl -L -o linux-native-ableton.zip https://github.com/velkajelka/linux-native-ableton/archive/refs/heads/main.zip
   unzip linux-native-ableton.zip
   cd linux-native-ableton-main
   ```
3. To install Live 12, you need your own copies of these:

   - the Push 3 recovery image 2.4.7 (Push3-RecoveryImage-2.4.7.zip)
   - the Windows installer of Live 12.4.17 Suite (ableton_live_suite_12.4.17_64.zip)

   If you want to update to 12.4.17 (latest version), you also need:
   - Push 3 update file 2.4.17 (update.swu)

   To install Live 11:

   - the Push 3 recovery image 1.2.23 (Push3-RecoveryImage-1.2.23.zip)
   - the Windows installer of Live 11.3.43 Suite (ableton_live_suite_11.3.43_64.zip)

   Access them on https://www.ableton.com/en/download/archive/, you need to have your own Ableton account and a valid license.
4. Put downloaded zips into the same folder, next to `install.sh`.
5. Run `install.sh`. Double-click it (it opens a terminal window that shows the progress and stays open at the end), or run it in a terminal:

   ```sh
   ./install.sh
   ```

The installation takes about 3 to 6 minutes and shows each of its 13 steps with a progress bar. You can delete the zips afterwards.

### Program loader

Live asks for the program loader at `/lib/ld-linux-x86-64.so.2`. Arch has it. Debian, Ubuntu, Mint and Fedora have it only at `/lib64/ld-linux-x86-64.so.2`.

When the link is missing, the installer asks `Create it now with sudo? [Y/n]`. Press Enter and type your password. This link is the only change outside your home folder. If you skip it, the installation still finishes, but Live does not start until you create the link:

```sh
sudo ln -s /lib64/ld-linux-x86-64.so.2 /lib/ld-linux-x86-64.so.2
```

### If the installation stops

Run `install.sh` again. It continues after the last finished step ("done by an earlier run") and needs less free space for the rest.

- The tools' messages are in `install.log` in the install folder. When a step fails, the installer shows its lines.
- A zip that is still being copied or downloaded, or is damaged, is reported as "not a complete zip".
- If the disk is full, the installer says so.
- Run on a complete installation, the installer asks "Install it again?". Your settings, licence and libraries stay. It refuses while Live is running.

<br>

## Uninstall

```sh
~/.local/share/ableton-live-12/uninstall.sh
```

It removes the program, the Core Library and the menu entry. Your User Library, recordings and projects in `<Music>/Ableton` always stay.

It asks whether to delete Live's settings and licence too (default: keep them). `--purge` deletes them without asking. It also asks whether to remove the loader link, if the installer made it. It refuses while Live is running.

<br>

## Not available in this build

While this appears like a fully functional build, it does not include some of the features the Windows build has, such as:

REX loops, VST2 (VST3 works), EXS24/SoundFont/Kontakt import, web views, video export, screen-reader support, and media keys.

<br>

## Where Live keeps its files

Live behaves like any Linux program and uses your home folder, the same places it uses on Windows and macOS:

| What | Where |
|---|---|
| Settings, log | `~/.config/Ableton/Live 12.4.7/` |
| Licence, file database | `~/.local/share/Ableton/` |
| Core Library, User Library, recordings, Factory Packs | `<Music>/Ableton/` (your desktop's Music folder, for example `~/Music` or a translated name) |

Live finds plug-ins in the usual folders (`~/.vst3`, `/usr/lib/vst3`, `/usr/local/lib/vst3`). Plug-ins keep their own settings and licences, shared with other programs. Windows plug-ins work through yabridge.

<br>

## Troubleshooting

| Problem | Cause and fix |
|---|---|
| Live does not start; a dialog names `/lib/ld-linux-x86-64.so.2` | The loader link is missing. Create it: `sudo ln -s /lib64/ld-linux-x86-64.so.2 /lib/ld-linux-x86-64.so.2` |
| "The audio engine is off" | Without `pipewire-alsa`, Live cannot share the sound card with the desktop. Install `pipewire-alsa` (see [Requirements](#requirements)), then restart Live. |
| The installer refuses the install folder | The path has a space or a quote. Live registers itself at every start through a command that does not quote its folder, so such a path gives an error dialog at each start. Choose another `--prefix`. |
| `innoextract` errors such as "Unexpected setup data version: 6.4.0.1" | Your system's innoextract is 1.9 or older. The installer uses its bundled copy first; check `install.log` for its messages. |
| `xdg-mime: ... qtpaths: command not found` in the terminal (Fedora) | Harmless. |
| Saving and exporting are deactivated | Live is not authorized yet. Authorize it with your Ableton account. |

<br>

## Contents

| Path | What it is |
|---|---|
| `install.sh` | The installer |
| `shim/` | `libmenufix.so` (prebuilt) and its sources |
| `tools/AbletonLive12-launcher` | The launcher, prebuilt from `tools/launcher.c` (static) |
| `tools/import-windows-content.sh` | Copies the Core Library, lessons, high-quality stem models and `Installation.cfg` (the edition: Suite) from the Suite installer |
| `tools/make-assets` | Makes Live's cursors and icon from the Suite's files; prebuilt from `tools/make-assets.cpp`, runs on Live's bundled Qt |
| `tools/kwin-plugin-rule.sh` | KDE: no minimize button on plug-in windows (the shim runs it) |
| `tools/bundled/innoextract` | innoextract 1.10-dev, which reads Live 12.4.7's installer |
| `tools/bundled/libxkbcommon*.so.0` | xkbcommon 1.5.0 from Debian 12, used only when the system has none |
| `tools/innoextract-compat.cpp` | Lets the bundled innoextract run on glibc 2.35 |
| `Options-desktop.txt` | Live options: ALSA MIDI, no start-up messages, no auto-updates |

<br>

## innoextract

Live 12.4.7's Suite installer is made with Inno Setup 6.4. innoextract 1.9, the latest release and the version most distributions ship, cannot read it ("Unexpected setup data version: 6.4.0.1"). Support for 6.4 exists only in innoextract's development code.

`tools/bundled/innoextract` is built from innoextract commit `6e9e34e`. Boost and libstdc++ are linked statically, and it needs glibc 2.35 or newer. If the bundled copy fails, the installer tries the system's innoextract. Fedora and openSUSE name the bzip2 library `libbz2.so.1`; the installer links it under the name innoextract expects, inside its work folder only.

## Third-party licences

- innoextract: zlib licence, see `tools/bundled/LICENSE.innoextract`.
- xkbcommon: MIT licence.
