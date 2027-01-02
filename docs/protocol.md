# Control protocol (draft)

Each pair of devices keeps one TCP connection secured with mutual TLS 1.3.
Certificates are self-signed, and their keys are pinned during pairing. Session
tickets are not used. A device that knows the other's address dials it.

## Framing

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Payload length, big-endian, at most 1 MiB |
| 4 | 1 | Channel: 0 core, 1 clipboard, 2 audio, 3 camera, 4 mirror, 5 sidecar, 6 unlock |
| 5 | 1 | Message type, defined by the channel |
| 6 | 2 | Reserved, must be zero |
| 8 | n | Payload |

An oversized length or a non-zero reserved field closes the connection.
Channel numbers never change meaning.

## Core channel (0)

Names are a length byte, at most 64, followed by UTF-8. Integers are big-endian.
Receivers ignore extra bytes at the end and, once connected, unknown types.

| Type | Name | Payload |
|---|---|---|
| 1 | HELLO | Protocol version (1 byte, now 1), name, channel bitmask (4 bytes), TCP port the sender listens on (2 bytes, may be missing) |
| 2 | PING | Empty |
| 3 | PONG | Empty |
| 4 | PAIR | One-time secret (16 bytes), name |
| 5 | CODE_START | Name |
| 6 | CODE_COMMIT | Commitment (32 bytes), name |
| 7 | CODE_NONCE | Random number (32 bytes) |
| 8 | CODE_REVEAL | Random number (32 bytes) |
| 9 | CODE_ACCEPT | Empty |

Each side sends HELLO after the TLS handshake, and the connection is open once
the other side's HELLO arrives. In TLS 1.3 a client can finish its handshake
before the server rejects it, so the handshake alone proves nothing. Anything
else sent first closes the connection, as does taking over 10 seconds.

## Discovery

Devices announce `_eco._tcp` with mDNS. The TXT record has `id`, the device ID in
hexadecimal. Only while waiting to pair, it also has `pair=1` and `name`.

Where mDNS is blocked, a searching device sends questions over UDP to the port
that it uses itself, by broadcast and to each address of its network. Every device
answers them.

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | `ECO1` |
| 4 | 1 | 1 question, 2 answer |
| 5 | 8 | Random token, copied into the answer |
| 13 | 32 | Answer: device ID |
| 45 | 2 | Answer: TCP port |
| 47 | 1 | Answer: 1 while waiting to pair, otherwise 0 |
| 48 | n | Answer: name, empty unless waiting to pair |

Questions are padded with zeros to at least 128 bytes, and shorter ones are
ignored, so that forged questions cannot multiply traffic.

Devices remember each other's address and port, whoever dialed. The one with the
lower ID dials, and the other one waits five seconds before it tries as well. If both connect at the same
moment, the connection dialed by the lower ID stays. Otherwise, a new connection
replaces an old one.

## Pairing by code

A waits for pairing, and B chose A from the list. `|` joins fixed-size parts, IDs
are the 32 bytes from the TLS certificates, and labels are 15 ASCII characters
and a zero byte.

1. B connects and sends CODE_START.
2. A picks a random Na and sends CODE_COMMIT with
   SHA-256(`eco-pair-commit` | ID of A | ID of B | Na).
3. B picks a random Nb and sends CODE_NONCE with it.
4. A sends CODE_REVEAL with Na, and B checks it against the commitment.
5. Both show the first four bytes of
   SHA-256(`eco-pair-digits` | ID of A | ID of B | Na | Nb), as a big-endian
   number modulo 1000000, with six digits.
6. Each side sends CODE_ACCEPT when its user confirms, within 60 seconds.
7. After sending and receiving CODE_ACCEPT, each side saves the other and sends
   HELLO. B ignores any HELLO before that.

Any other order closes the connection, and A handles one B at a time.

## Pairing by link

1. Device A shows `eco://pair?host=ADDRESS&port=PORT&id=ID&secret=SECRET`. The
   ID and secret are in hexadecimal.
2. Device B connects and checks that A's key matches the ID.
3. B sends PAIR, then HELLO.
4. A checks the secret, saves B's ID, and answers with HELLO.
5. B saves A's ID and address.

The secret works once, for two minutes.

## Clipboard channel (1)

Both messages start with a version: a counter (8 bytes), then the ID of the device
where the text was copied (32 bytes).

| Type | Name | After the version |
|---|---|---|
| 1 | STATE | Nothing |
| 2 | TEXT | UTF-8 text without zero bytes, at least 1 byte |

- Copying text sets the counter to one more than the newest known one. The higher
  counter is newer, and if they are equal, the higher ID. Counters above 2^62 are
  invalid.
- A device that receives a newer TEXT puts it on its clipboard and passes it on,
  unchanged, to its other devices. It ignores any other TEXT.
- Both sides send STATE when they connect. Whoever has a newer text than the other
  side's STATE answers with TEXT.

## Media

Live audio and video do not use this connection, because one lost TCP segment
would stall everything behind it. The control channel negotiates a separate
encrypted media stream instead.
