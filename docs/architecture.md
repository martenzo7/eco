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

## Decisions

| Choice | Reason |
|---|---|
| C17 and Make | Few dependencies, direct access to PipeWire, PAM and BlueZ APIs |
| TLS 1.3 over TCP for control, not QUIC | OpenSSL and Android both support it directly; QUIC in C adds much more code |
| Android first | iOS restricts background work, screen control and clipboard access |
| X11 first, then Wayland | X11 is the development machine's session and allows clipboard access without a compositor extension |

## Adding a plugin

1. Add a channel in `include/eco/packet.h` and `docs/protocol.md`.
2. Create `src/plugins/<name>/<name>.c` exporting a `struct eco_plugin`.
3. List it in `src/plugins/builtin.c`. The Makefile finds the file itself.
