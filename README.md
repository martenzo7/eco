# eco

An open source device ecosystem for Linux: your phone, tablet and PC working
together.

**Status:** early. The daemon skeleton builds and runs, but there is no
networking yet and every feature below is a placeholder.

## Core features

- Bluetooth connecting from mobile to unlock PC
- Audio control for all connected devices with smart streaming
- Universal clipboard
- Device mirroring
- Sidecar for tablets
- Continuity camera

## Build

Needs GCC and Make.

```sh
make            # builds build/ecod
make check      # runs the tests with sanitizers
./build/ecod    # Ctrl+C to stop
```

## Layout

| Path | Contents |
|---|---|
| `include/eco/` | Internal API: event loop, packets, plugins, logging |
| `src/core/` | The `ecod` daemon |
| `src/plugins/` | One directory per feature |
| `tests/` | Unit tests |
| `docs/` | [Architecture](docs/architecture.md) and [protocol](docs/protocol.md) |

The Android app will live in `android/`, starting at milestone 0.3.

## Milestones

In build order. Each feature depends on the core; other dependencies are
listed. A milestone is finished when its **Done when** line is true.

### 0. Core

- [x] **0.1 Skeleton:** event loop, plugin host, packet framing, tests
- [ ] **0.2 Identity and transport:** device key and certificate, mutual TLS 1.3 with pinned peers, keepalive
- [ ] **0.3 Android app shell:** foreground service, same framing and TLS
- [ ] **0.4 Discovery and pairing:** mDNS, QR code pairing, list and revoke devices
- [ ] **0.5 Reliability:** automatic reconnect, protocol version and capability exchange, parser fuzzing
- [ ] **0.6 Control:** D-Bus API, `ecoctl` command line tool, configuration file

**Done when** a phone pairs by QR code, reconnects by itself after Wi-Fi drops,
and unpaired devices are refused.

### 1. Universal clipboard

- [ ] **1.1** PC to phone, text, on X11
- [ ] **1.2** Phone to PC through a share action and quick settings tile (Android blocks background clipboard reads)
- [ ] **1.3** Loop prevention, size limits, skip content marked as a password
- [ ] **1.4** Images and files
- [ ] **1.5** Wayland: data-control protocol, plus a GNOME solution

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
