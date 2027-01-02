# Architecture

```
 phone / tablet app                       Linux PC
+------------------+   control: TLS 1.3   +-----------------------------+
| pairing, plugins | <------------------> | ecod (user service)         |
|                  |   media: encrypted   |  core: loop, transport,     |
| camera, screen   | <------------------> |        pairing, packets     |
+------------------+                      |  plugins: clipboard, audio, |
         |                                |   camera, mirror, sidecar,  |
         | BLE challenge                  |   unlock                    |
         +------------------------------> +-----------------------------+
```

## Rules

- **Core knows no features.** It moves packets; plugins give them meaning.
- **Plugins do not call each other.** Shared needs, such as the media
  pipeline, move into the core.
- **One event loop, no blocking.** Media work runs on separate threads and
  talks to the loop through file descriptors.
- **Plugins are compiled in, not loaded at run time.** This avoids a stable
  ABI and keeps other code out of a process that can unlock the PC.
- **A plugin that cannot run is skipped.** The daemon keeps going.
- **All remote input is hostile,** even from paired devices. Parsers check
  lengths first and have tests that run with sanitizers.
- **ecod never runs as root.** Anything privileged goes in a small separate
  helper with a narrow interface.

- **Connections are freed only by the one-second tick.** `eco_conn_close()` can
  therefore be called from any callback without leaving dangling pointers.

- **`ecoctl` decides nothing.** Its menus and commands send the same requests to
  `ecod`. `src/ctl/term.c` comes from `enc` and keeps its MIT notice.

- **Plugins must not log what they carry.** The clipboard logs sizes only.

## Trust

- A device is its P-256 key. Its ID is the SHA-256 of the public key. The key
  is in `~/.local/share/eco/identity.key`, and trusted IDs are in `peers`.
- Certificates are only a container for the key. Their dates and names are
  ignored, and session resumption is off because it would skip the key check.
- The pairing link carries the first PC's ID and a one-time secret. The ID
  tells the new device whom to trust, and the secret proves to the first PC
  that the new device saw the link.
- Without a link, both devices show six digits derived from both keys and two
  random numbers. Equal digits mean that nobody sits in between. The exchange
  commits to a number first (`include/eco/code.h`), so an attacker gets one
  guess in a million for each time a person confirms.
- Addresses are only searched while a person waits on the search screen, at 250
  per second, and only on private networks. Faster would overflow the kernel's
  table of neighbours, which holds about 1000.
- What discovery finds is never trusted, only tried: anyone on the network can
  announce anything.
- A device that has not paired yet can only send pairing messages.

## Decisions

| Choice | Reason |
|---|---|
| C17 and Make | Few dependencies, direct access to PipeWire, PAM and BlueZ APIs |
| TLS 1.3 over TCP for control, not QUIC | OpenSSL and Android both support it directly; QUIC in C adds much more code |
| Unix socket for `ecoctl`, D-Bus later | No extra dependency, and it works without a desktop session |
| Avahi for mDNS | Most Linux desktops already run it, and two mDNS services on one PC conflict. Android has mDNS built in |
| Android first | iOS restricts background work, screen control and clipboard access |
| X11 first, then Wayland | X11 is the development machine's session and allows clipboard access without a compositor extension |

## Adding a plugin

1. Add a channel in `include/eco/packet.h` and `docs/protocol.md`.
2. Create `src/plugins/<name>/<name>.c` exporting a `struct eco_plugin`.
3. List it in `src/plugins/builtin.c`. The Makefile finds the file itself.
