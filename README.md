# eco

An open source device ecosystem for Linux: your phone, tablet and PC working
together.

**Status:** early. Linux PCs can find each other, pair, and share one text
clipboard. The other features below are still placeholders, and there is no phone
app yet.

## Core features

- Bluetooth connecting from mobile to unlock PC
- Audio control for all connected devices with smart streaming
- Universal clipboard
- Device mirroring
- Sidecar for tablets
- Continuity camera
- Unified Cloud Storage(Ex: Pc + Phone + Tablet = 1TB)

## Build

Needs GCC, Make, pkg-config, OpenSSL 3, Avahi and XCB. On Debian:

```sh
sudo apt install gcc make pkg-config libssl-dev libavahi-client-dev libxcb1-dev libxcb-xfixes0-dev
```

 Finding devices needs the `avahi-daemon` service
to run. The tests also need Python 3, `openssl` and
`avahi-browse`, and for the clipboard `xvfb`, `xclip` and `python3-xlib`.

```sh
make -j4          # builds build/ecod and build/ecoctl
make -j4 check    # runs the tests with sanitizers
make install      # installs to ~/.local
```

## Use

Open the menus with `ecoctl` on both PCs. It starts the `ecod` daemon in the
background if needed, and `ecod` keeps running after you quit.

1. On one PC, choose **Pair a new device**.
2. On the other, choose **Find a nearby device** and pick the first one.
3. Both show a six-digit number. If it is the same, press `y` on both.

There are no addresses to type, and paired devices find each other again when
their address changes. **Devices** shows who is connected, and can forget one.

Many shared Wi-Fi networks block the usual announcements (mDNS). While you search,
`ecod` therefore also asks the addresses of your network directly, the closest
ones first. That is quick at home, and takes up to a minute on a big network. Both
devices must use the same `port`.

If a network keeps devices apart completely, as guest Wi-Fi often does, or they
are on different networks with a router in between, press `l` while pairing to get
a link, and use **Join with a link** on the other PC. This needs a route between
the two.

Pairing by link also works as commands, for scripts:

```sh
ecoctl pair             # on the first: prints a link, valid once for two minutes
ecoctl join 'LINK'      # on the second
ecoctl peers            # shows paired devices
ecoctl forget ID        # unpairs one
```

### Clipboard

Copy text on one connected device and paste it on any other. There is one
clipboard for all of them:

- It reaches every device in the group, also those that are only connected
  through another one. **Everything you copy is therefore visible on all of them.**
- A device that was away gets the latest text when it connects again.
- Text that a password manager marks as secret is not shared. Passwords copied
  from elsewhere, such as a web page, look like any other text and are.
- Text can be up to 1 MiB long. Images and files stay local for now.

To turn it off on a device, set `clipboard = no` in its configuration.

### Running ecod

To stop `ecod`, run `pkill -x ecod`. If `ecoctl` started it, its log is in
`$XDG_RUNTIME_DIR/eco/ecod.log`. To start it at login instead, run
`make install` and `systemctl --user enable --now ecod`.

The link contains a secret, so share it privately. `ecod` listens on TCP port
47321 on every network interface. A firewall must allow that port, UDP
port 47321 for searching, and UDP port 5353 for mDNS. Settings go
in `~/.config/eco/config`, and all are optional:

```ini
name = My PC
port = 47321
# Listen on one address only
listen = 192.168.1.5
# Announce this PC and find others. With "no", devices only use known addresses
discovery = yes
# Share the clipboard with connected devices
clipboard = yes
# Seconds of silence before a ping, and before giving up
ping_interval = 15
ping_timeout = 45
```

## Layout

| Path | Contents |
|---|---|
| `include/eco/` | Internal API: event loop, connections, packets, plugins |
| `src/core/` | The `ecod` daemon |
| `src/ctl/` | The `ecoctl` command and its menus |
| `src/plugins/` | One directory per feature |
| `tests/` | Unit tests, and a test that runs real daemons |
| `docs/` | [Architecture](docs/architecture.md) and [protocol](docs/protocol.md) |

The Android app will live in `android/`, starting at milestone 0.3.

## Milestones

In build order. Each feature depends on the core; other dependencies are
listed. A milestone is finished when its **Done when** line is true.

### 0. Core

- [x] **0.1 Skeleton:** event loop, plugin host, packet framing, tests
- [x] **0.2 Identity and transport:** device key and certificate, mutual TLS 1.3 with pinned peers, keepalive
- [ ] **0.3 Android app shell:** foreground service, same framing and TLS
- [ ] **0.4 Discovery and pairing**
  - [x] One-time pairing links, list and forget devices
  - [ ] Scan the link as a QR code from the Android app
  - [x] Find devices with mDNS or by asking addresses directly, and pair by comparing a code
- [ ] **0.5 Reliability**
  - [x] Automatic reconnect, protocol version and channel exchange, random-input parser tests
  - [ ] Coverage-guided fuzzing with libFuzzer (needs Clang)
- [ ] **0.6 Control**
  - [x] `ecoctl` with menus and commands, and the configuration file
  - [ ] D-Bus API for desktop integration

**Done when** a phone pairs by QR code, reconnects by itself after Wi-Fi drops,
and unpaired devices are refused.

### 1. Universal clipboard

- [x] **1.1** Text between all connected PCs, on X11, with loop prevention, a size limit, and without passwords from password managers
- [ ] **1.2** PC to phone, and phone to PC through a share action and quick settings tile (Android blocks background clipboard reads)
- [ ] **1.3** Images and files
- [ ] **1.4** Wayland: data-control protocol, and check how well GNOME works through Xwayland

**Done when** text and images copy both ways without echoing back.

### 2. Audio control and smart streaming

- [ ] **2.1** Control phone media from the PC and PC media (MPRIS) from the phone
- [ ] **2.2** Per-device volume and output selection through PipeWire
- [ ] **2.3** Stream phone audio to the PC, and PC audio to the phone
- [ ] **2.4** Smart switching: audio follows the active device, pauses for calls, with a manual override

**Done when** starting playback on one device moves the headphones to it, and
the user can turn that off.

### 3. Continuity camera

- [ ] **3.1** Shared media pipeline: encrypted low-latency stream, hardware decode
- [ ] **3.2** Phone camera appears as a webcam through `v4l2loopback`
- [ ] **3.3** Switch lens, resolution and torch from the PC
- [ ] **3.4** Phone microphone as an input; native PipeWire camera

**Done when** the phone works as a webcam in a browser video call.

### 4. Device mirroring

Uses the media pipeline from 3.1.

- [ ] **4.1** Launch and manage `scrcpy` for a paired phone
- [ ] **4.2** Native view-only mirroring without ADB
- [ ] **4.3** Native mouse and keyboard control through an accessibility service
- [ ] **4.4** Phone audio, rotation, drag and drop files

**Done when** a phone can be viewed and controlled without enabling ADB.

### 5. Sidecar for tablets

Uses the media pipeline from 3.1, in the other direction.

- [ ] **5.1** Mirror the PC screen to the tablet
- [ ] **5.2** Extend the desktop with a virtual monitor
- [ ] **5.3** Touch input, then stylus pressure and tilt
- [ ] **5.4** Latency tuning, USB connection, arrangement saved per tablet

**Done when** a tablet works as a second monitor with a pressure-sensitive pen.

### 6. Bluetooth unlock

Last on purpose: a bug here is a security hole. Needs 0.4.

- [ ] **6.1** Written threat model covering relay, replay and a stolen phone
- [ ] **6.2** BLE link with a signed one-time challenge, key held in Android Keystore
- [ ] **6.3** Unlock the session after the user confirms on the phone
- [ ] **6.4** Lock when the phone leaves (signal strength may lock, never unlock)
- [ ] **6.5** Optional PAM login; the password always keeps working
- [ ] **6.6** Independent security review before it is enabled by default

**Done when** confirming on the phone unlocks the PC, and replayed, relayed
without confirmation, or revoked requests all fail.
