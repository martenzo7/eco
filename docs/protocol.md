# Control protocol (draft)

Each pair of devices keeps one TCP connection secured with mutual TLS 1.3.
Certificates are self-signed and pinned during pairing. The transport is not
implemented yet; the framing below is, in `src/core/packet.c`.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Payload length, big-endian, at most 1 MiB |
| 4 | 1 | Channel: 0 core, 1 clipboard, 2 audio, 3 camera, 4 mirror, 5 sidecar, 6 unlock |
| 5 | 1 | Message type, defined by the channel |
| 6 | 2 | Reserved, must be zero |
| 8 | n | Payload |

An oversized length or a non-zero reserved field closes the connection.
Channel numbers never change meaning.

Live audio and video do not use this connection, because one lost TCP segment
would stall everything behind it. The control channel negotiates a separate
encrypted media stream instead.
