<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 in the codeplug

The stored records of P25 channels and systems, on the generic layer of [channel-modes.md](channel-modes.md). Little
endian throughout. The firmware's codec is `core/p25/p25_codeplug.c` (`CONFIG_P25`, `CONFIG_P25_TRUNK`). The radio core
runs a conventional channel (kind 2) where the build has `CONFIG_P25` and the board's air interface receives P25
([p25.md](p25.md) 7.1); elsewhere it is parked ([channel-modes.md](channel-modes.md) 6). With `CONFIG_P25_TRUNK` it
runs a trunked channel (kind 3) the same way ([p25-trunking.md](p25-trunking.md) 7).

| Id | Kind | System type |
|---|---|---|
| 2 | P25 conventional | P25 key system: the traffic keys conventional channels select (2.4) |
| 3 | P25 trunked | P25 trunked system |

## 1. Radio-wide record (kind 2)

Key 0x0A00 + 2 ([channel-modes.md](channel-modes.md) 5.5), read by both kinds:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Unit ID, 1 to 0xFFFFFE; 0, absent or out of range = the radio's DMR ID |

A channel's own unit ID is the record's per-channel DMR ID; a trunked system's is the system's own ID (7.1). The
narrowest one set counts. The radio-wide one is also the VFO's.

## 2. Conventional channel (kind 2)

The tag ([channel-modes.md](channel-modes.md) 2): flag bit 0 transmit allowed; the system, if any, is the P25 key
system (2.4). The parameter block:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Bits 0-1 squelch: 0 normal (every call of the RX NAC), 1 selective (2.1); 2 and 3 read as normal. Bits 2-7: 0 |
| 1 | 2 | RX NAC: bit 15 set = bits 11-0 hold the NAC, 0xF7E = any NAC; clear = 0x293. Bits 12-14: 0 |
| 3 | 2 | TX NAC: the same encoding; clear = the RX NAC, 0x293 when the RX NAC is any |
| 5 | 1 | ALGID of the channel's traffic key (2.4); 0x80, 0x00 and 0xFF = none, a clear channel |
| 6 | 2 | Key ID of the channel's traffic key; 0 on a clear channel |

A zeroed block, or none, is normal squelch on NAC 0x293 both ways; with the tag's flag bit 0 clear, receive only.
0xF7F is refused as an RX NAC (read as 0x293), and 0xF7E and 0xF7F as a TX NAC (read as the default). A block shorter
than 8 octets (one written before the key fields) is a clear channel. Any other ALGID is kept as stored; whether the
radio can use it is the radio core's concern ([p25-encryption.md](p25-encryption.md)). The firmware writes all 8
octets, a clear channel as 0x80 and key ID 0.

The base record carries:

| Record field | Use |
|---|---|
| Name, RX and TX frequency, power, TX time-out, scan skip | As any channel |
| Contact | The talk target: a group contact = talk group (1-65535), a private contact = a unit call, the all-call contact = talk group 65535, none = talk group 1 |
| RX group list | Kept; for several receive talk groups later |
| Per-channel DMR ID | This radio's unit ID on the channel; unset = the radio-wide one (1) |
| Direct mode | Talkaround (2.2) |
| Mode, receive only | DMR, receive only, always (the safe stand-in) |

### 2.1 Selective squelch

Selective plays, of the calls on the RX NAC:

| Call | Played |
|---|---|
| A group call to the channel's talk group | yes |
| A group call to talk group 65535 (everyone) | yes |
| A unit call to this radio's unit ID | yes |
| Anything else | no: tracked and shown as another talk group, not played |

On a channel whose contact is a private one (a unit call) or the all-call contact, selective plays the everyone talk
group and unit calls to this radio. Normal squelch plays every call of the NAC. The record's RX group list is to widen
selective later: its group contacts' talk groups are played too, the talk group first. Until then it is kept and not
read.

### 2.2 Talkaround

Two values: on, or automatic. The record's direct mode set is on (status symbols say the call is direct, as to
another radio). Clear is automatic: on where RX and TX are the same frequency, off otherwise (as to a repeater). There
is no stored "off" for a simplex frequency: a zeroed record is automatic, which is right for both kinds of channel.

### 2.3 Writing from the radio

A P25 channel the radio saves (a VFO in P25 stored as a channel, a mode changed for now made permanent) is written as
[channel-modes.md](channel-modes.md) 2.4 gives: the base record as the safe stand-in, then a new tag of kind 2 with no
system, transmit allowed from the channel and a full parameter block: the RX and TX NAC, and the squelch selective
where the settings name a talk group to hear, else normal. Its contact is the stored contact of the talk target, if
any (else none: talk group 1). Talkaround on sets the direct-mode bit; automatic and off leave it clear (automatic, 2.2).
A session unit ID is not stored. A channel saved from the radio's settings keeps the key it held (clear on a
channel that was not P25). Editing a channel that is P25 already rewrites its record and lets the tag follow,
the block kept byte for byte; a copy at another number takes the source's tag ([channel-modes.md](channel-modes.md)
2.4). When the channel editor changed the NAC ([ui.md](ui.md) 2.1), the record is written as the safe stand-in and
the tag follows it, then the edited NACs and the squelch as read are written over the front of its block
([channel-modes.md](channel-modes.md) 2.4): the system, the fallback, the other flags and any later bytes of the block
stay, and under a tag with the base-record flag the record keeps its own mode. A copy takes its source's tag first. A plain channel in P25 takes the
edited NACs in place of the settings'. A channel the editor's Mode row made P25 is written the same way with a new
tag and block: NAC 0x293 both ways (unless edited), squelch normal, its talk target and talkaround as the editor shows
them.

### 2.4 Keys: the P25 key system (type 2)

A keyed channel's traffic key is a traffic key ([channel-modes.md](channel-modes.md) 5.4) of the P25 key system: a
system of type 2, built with `CONFIG_P25_KEYLOAD`. The system record is the generic header
([channel-modes.md](channel-modes.md) 7.1) with an empty type block: the system has no identity of its own and no
system channels. Its transmit flag works as [channel-modes.md](channel-modes.md) 7.1 gives: clear (listen only), a
channel whose tag names the system never transmits. The keyloader and the Codeplug Editor create the system with
transmit allowed.

The key is the system's traffic key whose ALGID and key ID match the channel's block, not a key encryption key. The
system is the one the channel's tag names when that is a type 2 system; otherwise (no system, or another type) the
lowest numbered type 2 system. One P25 key system is the normal case: the keyloader ([p25-keyload.md](p25-keyload.md)
4) creates it on its first load and the Codeplug Editor shows and fills the same one.

The P25 traffic key record extends the generic one:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | System |
| 1 | 1 | ALGID |
| 2 | 2 | Key ID, little endian |
| 4 | 1 | Flags: bit 4 key encryption key (KEK); bits 0-3 and 5-7 written 0 |
| 5 | 1 | Keyset ID; the Codeplug Editor writes 1 |
| 6 | 2 | Storage location number (SLN), little endian; 0xF000-0xFFFF are KEKs |
| 8 | L | The key: 32 octets for AES-256 (ALGID 0x84) |

The keys are secrets ([channel-modes.md](channel-modes.md) 8). A channel whose key is missing receives as any channel
does (a call encrypted with a held key is decrypted, a clear call plays) and refuses PTT.

## 3. Trunked system (type 3)

Read by the trunking follower ([p25-trunking.md](p25-trunking.md) 6).

The generic header ([channel-modes.md](channel-modes.md) 7.1), with identity length 5 and flag bit 1 (transmit side)
clear by default: a system without it is listen only, and the radio never registers or transmits on it. The own ID is the radio's unit ID on the system, 0 = the radio-wide one (1).

The radio never registers, affiliates or transmits on a system whose WACN is 0xBEE00 through 0xBEEFF (`WACN & 0xFFF00
== 0xBEE00`) or whose system ID is 0x00A, whatever flag bit 1 says. The values are `P25_WACN_NO_TX`,
`P25_WACN_NO_TX_MASK` and `P25_SYSID_NO_TX` in `core/p25/p25.h`. The editor shows such a system as listen only: its
form locks Transmit, hides the own ID, the control channels' TX frequency and the plan's TX offset, and the saved
record has flag bit 1 clear. Nothing else is erased: the own ID, the TX frequencies, the TX offsets and the
no-registration bit stay as entered. A test compares the editor's constants with `core/p25/p25.h`.

The type's block:

| Offset | Size | Field |
|---|---|---|
| 0 | 3 | WACN, bits 19-0; 0xFFFFFF = any |
| 3 | 2 | System ID, bits 11-0; 0xFFFF = any |
| 5 | 2 | Control channel NAC: bit 15 set = bits 11-0 hold it; clear = any |
| 7 | 1 | Options: bit 0 skip encrypted calls; bit 1 use only the programmed channel plan (don't learn it from the control channel); bit 2 don't register or affiliate (PTT asks for a voice channel at once). Bits 3-7: 0 |
| 8 | 1 | Hold time on the voice channel after a call in seconds, 0 = none (back to the control channel at once) |
| 9 | 1 | Change site below this dBm (signed; 0 = the radio's roaming threshold) |

Authentication and traffic keys are appended later; keys use the traffic key family
([channel-modes.md](channel-modes.md) 5.4).

### 3.1 Sites

Generic entries ([channel-modes.md](channel-modes.md) 7.2) of class 1, one per site; the group is the site's number
in the system (0-254). Body: RFSS (1), site (1), 0xFF = not known. Both are for display and roaming only.

### 3.2 Control channels

Entries of class 0, flag bit 0 set, group = the site's. Entry order is the hunt order: the first is the primary.
Body: the channel number (2: identifier in bits 15-12, channel in bits 11-0; 0 = given by frequency only), RX Hz (4),
TX Hz (4: the inbound frequency where the radio sends its requests; 0 = from the channel number and the identifier's
transmit offset).

### 3.3 Channel identifier plan

Entries of class 2, group = the identifier (0-15), at most one each. An identifier not programmed is learned from the
control channel. Body:

| Offset | Size | Field |
|---|---|---|
| 0 | 4 | Base frequency Hz |
| 4 | 4 | Channel spacing Hz |
| 8 | 4 | Transmit offset Hz, signed (inbound minus outbound; 0 = take it from the control channel) |
| 12 | 4 | Bandwidth Hz |
| 16 | 1 | Channel type: 0 FDMA, 1 TDMA |
| 17 | 1 | TDMA: slots per carrier (0 = 2) |

## 4. Trunked channel (kind 3)

The tag names the system; flag bit 0 (transmit allowed) clear by default, and the transmit side needs it, the
system's transmit side (3), a unit ID and a talk group; bit 2 with the fallback fields: the
channel's own fallback, else the system's; kind bit 4: no fallback on this channel. The parameter block:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | Bit 0: follow every group of the system; clear: the talk group and the RX group list only. Bits 1-7: 0 |

The talk group is the record's contact, the groups followed its RX group list (group IDs 1-65535). Following every
group is the channel's choice, so one system can have a channel that follows all and others that follow a few.
