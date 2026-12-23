# Linux host

Native C11 Wayland host with PipeWire audio, Wayland/portal capture and input, hardware HEVC/H.264 encoding (NVENC, VA-API, and x264/OpenH264 software fallback), native Wayland Hub UI, clipboard sync (`wl-clipboard`), sleep inhibit, Wake-on-LAN, and in-app updates.

## Install

- **Arch Linux / Omarchy (x86_64):**
  ```sh
  sudo pacman -U tailremote-*.pkg.tar.zst
  systemctl --user enable --now tailremote-host.service
  ```
- **Ubuntu 24.04+ / Debian (amd64 / arm64):**
  ```sh
  sudo apt install ./tailremote*amd64.deb   # or tailremote*arm64.deb
  systemctl --user enable --now tailremote-host.service
  ```

- **Ubuntu 22.04 (experimental, build it yourself):** the release `.deb` needs Ubuntu 24.04+ libraries. See [Ubuntu 22.04](#ubuntu-2204).

Enable HTTPS Certificates in your [Tailscale Admin Console](https://login.tailscale.com/admin/dns) (or switch TailRemote to **LAN / VPN** mode), then run `tailremote status` or open the Hub UI (`tailremote`) to connect.

## Support Matrix

### Tested & Supported

These environments are actively tested on real x86_64 and ARM64 (`.deb`) setups and receive full bugfix support:

| Environment | Packaging | Capture & Input | Audio | Virtual Display | Hardware Video |
| :--- | :--- | :--- | :---: | :---: | :--- |
| **Hyprland** (Omarchy / Arch) | `.pkg.tar.zst` | Native Wayland / wlroots | **Yes** | **Yes** | NVENC / VA-API / SW |
| **Sway** (Arch / Ubuntu / Debian) | `.pkg.tar.zst` / `.deb` | Native Wayland / wlroots | **Yes** | **Yes** | NVENC / VA-API / SW |
| **GNOME Wayland** (Ubuntu 24.04+ / Arch) | `.deb` / `.pkg.tar.zst` | `xdg-desktop-portal` + PipeWire | **Yes** | **Yes**¹ | NVENC / VA-API / SW |
| **KDE Plasma 6 Wayland** (Arch / Ubuntu / Debian) | `.pkg.tar.zst` / `.deb` | `xdg-desktop-portal` + PipeWire | **Yes** | **Yes**² | NVENC / VA-API / SW |

<sub>¹ GNOME virtual displays use `xdg-desktop-portal` with live Match Screen resize; requires a one-time local approval (remembered automatically) and an active unlocked session.</sub><br />
<sub>² KDE virtual displays require Plasma 6.5+ (live Match Screen resize requires Plasma 6.8+) and a one-time local approval (remembered automatically).</sub><br />
<sub>System audio uses PipeWire across all supported sessions. Display wake (DPMS) works on Hyprland and Sway; sleep inhibit works everywhere.</sub>

### Best-Effort

May work via standard Wayland protocols, without per-compositor guarantees:

- Other Wayland compositors implementing `xdg-desktop-portal` (`ScreenCast` + `RemoteDesktop`) + PipeWire, or standard `wlroots` screencopy / virtual-pointer / virtual-keyboard protocols (e.g. Niri, River, COSMIC).
- Other Linux distributions (e.g. Fedora, NixOS, openSUSE) built from source with CMake + Ninja.

### Not Supported

- **X11 sessions** (Wayland only).
- Legacy distributions without PipeWire and `xdg-desktop-portal`.

## Requesting New Distros or Compositors

To keep issues organized, please upvote or comment on the pinned **[Linux Support Tracking Issue (#1)](https://github.com/LewisOrton/tailremote/issues/1)** for additional distributions, package formats (`.rpm`, Nix, Flatpak), Wayland compositors, or architectures. Open a separate issue only for concrete bugs on **Tested & Supported** setups above.

## Build from source

Requires CMake 3.20+, Ninja, pkg-config, a C11 compiler, Wayland development headers (`wayland-protocols`), and OpenSSL (`libssl-dev` / `openssl`). Install PipeWire (`libpipewire-0.3-dev`) for audio/portal capture and `libsystemd` (`libsystemd-dev`) for `xdg-desktop-portal` support, plus `libei` (`libei-dev`) for virtual display input (`libxkbcommon` and `wl-clipboard` are runtime dependencies):

```sh
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build
```

Run the C contract test suite with:

```sh
ctest --test-dir linux/build --output-on-failure
```

### Ubuntu 22.04

Build the package on Ubuntu 22.04 (or in an `ubuntu:22.04` container):

```sh
sudo apt install gcc cmake ninja-build pkg-config libwayland-dev wayland-protocols \
  libpipewire-0.3-dev libssl-dev libsystemd-dev python3 dpkg-dev binutils
cmake -S linux -B linux/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DTAILREMOTE_VERSION=2.4.0
cmake --build linux/build
./linux/packaging/deb/build-deb.sh --binary linux/build/tailremote --version 2.4.0~ubuntu22.04.4
sudo apt install ./tailremote_2.4.0~ubuntu22.04.4_*.deb
```

Limitations compared with 24.04:

- **Approval on every connection:** the 22.04 `RemoteDesktop` portal cannot remember permission, so someone must accept the GNOME sharing prompt at the machine each time, unless you turn on [unattended access](#unattended-access-on-ubuntu-2204).
- **Remote control is off by default in that prompt:** turn on **Allow remote interaction** before clicking **Share**, otherwise the session is view-only.
- **System audio needs PipeWire as the sound server:** the 22.04 desktop uses PulseAudio by default, which the host cannot capture.
- **No GNOME/KDE virtual displays:** `libei` is not packaged for 22.04.
- **No automatic updates:** the release manifest has no 22.04 package, so install new versions by hand.
- **Wayland only:** choose "Ubuntu" rather than "Ubuntu on Xorg" at login. NVIDIA machines may default to Xorg.

#### Sharing several monitors on GNOME

Select every monitor you want to reach in the GNOME sharing prompt, then switch between them in the viewer or open one in each browser tab. On Ubuntu 24.04 the selection is remembered; choosing a monitor that was not selected shows the prompt again, so select all of them that time. On 22.04 the prompt appears on every connection and every switch unless unattended access is on.

#### Unattended access on Ubuntu 22.04

To connect without the GNOME sharing prompt, run this once in the desktop session (it is off by default):

```sh
tailremote unattended on    # "off" restores the prompt, no argument shows the current state
```

- Anyone who can sign in to TailRemote can then view and control the desktop with no approval at the machine. Prefer Tailscale over `--direct`, where the token alone is enough.
- A user must be logged in, and the screen must be unlocked: GNOME refuses new connections while locked, and a session that was open when it locked freezes until you reconnect.
- Ubuntu locks after 5 idle minutes by default, which blocks later connections. To prevent that, run `gsettings set org.gnome.desktop.screensaver lock-enabled false`; anyone at the machine can then use it.
- It uses GNOME's internal Mutter interface, so it only applies to GNOME desktops whose portal cannot remember permission. Ubuntu 24.04 does not need it.
