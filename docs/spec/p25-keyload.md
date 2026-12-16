<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 key loading over UDP

**Proof of concept.** The radio's side of P25 manual rekeying: a key fill program on the host loads traffic keys
(TEKs) and key encryption keys (KEKs, the UKEK among them) over the USB network link, with no key fill hardware.
`CONFIG_P25_KEYLOAD` (off by default; needs `CONFIG_P25` and `CONFIG_DMR_IP_GATEWAY`). Code: `core/p25/p25_kmm.c`
(protocol), `core/p25/p25_keystore.c` (storage), `core/net/p25_dli.c` (UDP). Test: `tests/host/p25KeyloadTest.c`.

Sources: the published descriptions of TIA-102.AACD-A (manual rekeying) and TIA-102.AACA-A (key management messages)
as implemented by the MIT-licensed KFDtool (`sw/control/KFDtool.P25`). The TIA texts themselves were not available.

## 1. Transport

| Item | Value |
|---|---|
| Port | UDP 49644, the radio's own address (`12.<DMR ID>`, [usb-network.md](usb-network.md); `12.255.255.254` takes TCP only) |
| Datagrams | One KMM per datagram, one reply per datagram, sent from port 49644 to the sender's port |
| From the air | Ignored: keys only from the USB link |

Every datagram starts with a 14-octet preamble:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Version, 0. Another version: dropped |
| 1 | 1 | MFID: 0x00 standard, 0x90 the Motorola session control form. Another MFID: Negative Acknowledgment, status 0x0A |
| 2 | 1 | ALGID: 0x80 (clear). Not checked on receive |
| 3 | 2 | Key ID, 0 |
| 5 | 9 | MI, all 0 |

The reply carries the request's MFID, ALGID 0x80, key ID 0 and MI 0.

## 2. KMM frame

Big endian throughout.

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Message ID |
| 1 | 2 | Message length: the body's length + 7 |
| 3 | 1 | Message format: bits 7-6 response kind (0 none, 1 delayed, 2 immediate). Replies send 0 |
| 4 | 3 | Destination RSI. Replies send the request's source RSI |
| 7 | 3 | Source RSI. Replies send the radio's RSI: the P25 unit ID for now, 0xFFFFFF without one |
| 10 | rest | Body |

A message length past the datagram: dropped, no reply.

| ID | Message | Radio's answer |
|---|---|---|
| 0x0D | Inventory Command | Inventory Response (0x0E), or Negative Acknowledgment |
| 0x13 | Modify Key Command | Rekey Acknowledgment (0x1D), or Negative Acknowledgment |
| 0x21 | Zeroize Command | Zeroize Response (0x22), empty body |
| 0x31 | Session Control | Session Control |
| other | | Negative Acknowledgment, status 0x03 |

Negative Acknowledgment (0x16) body: message ID (1), message number (2, always 0), status (1).

| Status | Meaning |
|---|---|
| 0x00 | Performed |
| 0x01 | Not performed |
| 0x02 | Item does not exist |
| 0x03 | Invalid message ID |
| 0x05 | Out of memory |
| 0x06 | Could not decrypt the message |
| 0x09 | Invalid algorithm ID |
| 0x0A | Invalid MFID |

## 3. Messages

### 3.1 Session Control (0x31)

Standard form (version 0): version, opcode, source device (KFD 1, MR 2). MFID 0x90 form (version 1): version,
opcode, source device, session type flag, then the session type (key fill 1) when the flag is 1. The radio answers
with source device 2 and, in the 0x90 form, the request's flag and session type.

| Request | Answer |
|---|---|
| Ready Request (1), standard | Ready General Mode (2) |
| Connect (1), 0x90 | Connect Ack (2) |
| Begin Session (8), 0x90 | Begin Session Ack (9) |
| Transfer Done (3) | Transfer Done (3) |
| End Session (4) | End Session Ack (5) |
| Disconnect (6) | Disconnect Ack (7) |

The radio keeps no session state: every message is answered on its own.

### 3.2 Inventory (0x0D)

Byte 0 of the command and of the response is the inventory type.

| Type | Command | Response |
|---|---|---|
| 0x02 active keyset IDs | type | type, count (2), keyset IDs (1 each): the keysets of the TEKs held, 1 when none is |
| 0xFD active keys | type, marker (3), max keys (2) | type, next marker (3), count (2), per key: keyset (1), SLN (2), ALGID (1), key ID (2). Next marker 0: the list is complete; otherwise the fill program asks again with it |
| 0xF9 keyset tagging | type | type, count (2), per keyset: format (bit 7 KEK keyset; no name, date or reserved fields), keyset ID, reserved (1) |
| 0x0B RSI items | type | type, count 1, RSI (3), message number (2, 0) |
| 0xFF KMF RSI | type | type, KMF RSI (3): 0xFFFFFF |
| 0xFE MNP | type | type, MNP (2): 0 |
| other | | Negative Acknowledgment, status 0x01 |

No response ever carries key material.

### 3.3 Modify Key Command (0x13)

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Decryption instruction format |
| 1 | 1 | Extended decryption instruction format |
| 2 | 1 | Decryption ALGID: 0x80 = keys in the clear |
| 3 | 2 | Decryption key ID |
| 5 | 1 | Keyset ID |
| 6 | 1 | ALGID of the keys |
| 7 | 1 | Key length L |
| 8 | 1 | Number of keys N, at most 16 |
| 9 | N x (5 + L) | Key items: format (bit 7 KEK, bit 5 erase), SLN (2), key ID (2), key (L) |

- Offsets 0-2 other than 0, 0, 0x80: the keys are encrypted under a KEK. **Not supported**: Negative
  Acknowledgment, status 0x06, and nothing is stored. Unwrapping needs TIA-102.AACA-1.
- N or L that don't match the body's length, L above 32, or N above 16: Negative Acknowledgment.
- A load replaces the key at the same keyset and SLN. An erase removes it (the ALGID, key ID and key it carries
  are placeholders and are ignored).
- Per item: ALGID 0x80 is refused (0x09). A key length that doesn't fit the algorithm is refused (0x01): DES-OFB
  0x81 8, triple DES 0x83 24, AES-256 0x84 32, ADP 0xAA 5; other algorithms take any length 1-32. An erase of a key
  not held: 0x02.

Rekey Acknowledgment (0x1D): message ID acknowledged (0x13), count (1), per item: ALGID (1), key ID (2), status (1),
in the command's order. All items are stored in one write: a failed write answers 0x01 for each.

A **UKEK** is a key item with the KEK bit set. A fill program usually puts KEKs in keyset 0xFF with an SLN in
0xF000-0xFFFF; the radio stores whatever keyset and SLN it is given.

### 3.4 Zeroize (0x21)

Removes every key of the P25 key system. The system record stays.

## 4. Storage

Keys are traffic keys ([channel-modes.md](channel-modes.md) 5.4) of one **P25 key system**: system type 2 of the
registry ([channel-modes.md](channel-modes.md) 4, [p25-codeplug.md](p25-codeplug.md) 2.4). The first load creates it
at the lowest free system number 0-7, named `P25 Keys`, transmit allowed, no identity; an existing one (the lowest
numbered, as one the Codeplug Editor made) is used instead. The Codeplug Editor shows the system and its keys, and a
conventional channel selects one of its traffic keys by ALGID and key ID.

The P25 traffic key record:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | System |
| 1 | 1 | ALGID |
| 2 | 2 | Key ID, little endian |
| 4 | 1 | Flags: bit 4 KEK |
| 5 | 1 | Keyset ID |
| 6 | 2 | SLN, little endian |
| 8 | L | The key |

The keys are secrets ([channel-modes.md](channel-modes.md) 8). The debug link shows only counts: `p25_keyload.*` in
the `net_svc` section (datagrams, refused items, TEKs and KEKs held).

## 5. Not done

- Keys encrypted under the UKEK (3.3), and OTAR.
- An RSI, KMF RSI and MNP of the radio's own: Load Config and Change RSI are answered 0x03.
- P25 voice decryption: the keys are stored, and nothing uses them yet.
- Codeplug Editor support for type 2 systems.
