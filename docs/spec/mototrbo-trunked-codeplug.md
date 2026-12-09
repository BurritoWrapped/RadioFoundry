<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# MOTOTRBO trunked systems in the codeplug

The stored records of a MOTOTRBO trunked system and its channels, on the generic layer of
[channel-modes.md](channel-modes.md): kind 6 and system type 6 ("MOTOTRBO trunked", short name TRBO). One type holds
three system kinds, told apart by the block's first octet (1):

| Kind | System | What the radio does |
|---|---|---|
| 0 | Capacity Plus (Cap+) | [capacity-plus.md](capacity-plus.md) |
| 1 | Linked Capacity Plus (LCP) | [capacity-plus.md](capacity-plus.md) 5 |
| 2 | Connect Plus | [connect-plus.md](connect-plus.md) |

A build with `CONFIG_DMR_CAPPLUS` reads them (`core/radio/radio_capplus_cp.c`, `radio_capplus.h`) and runs the
engine of the system's kind. Every kind is receive only: nothing here ever lets the radio transmit on the system. The
Codeplug Editor writes the records and zone sharing carries them. Little endian throughout. Host test:
`tests/host/cpCodeplugTest.c`, with the shared vectors `cpsys` and `cpchan` in `tests/vectors/channel-modes.txt`.

The radio runs the systems of the type numbered 0 to `RADIO_CP_SYSTEMS` - 1 (0 to 7). A record at a higher number is
kept and not run: its channels are unavailable.

## 1. System (type 6)

The generic header ([channel-modes.md](channel-modes.md) 7.1), with:

| Header field | Use |
|---|---|
| Flag bit 0 (needs its secret) | Not used: no kind has a secret. Written 0, ignored |
| Flag bit 1 (transmit side) | Not used: the system is always listen only. Written 0, ignored |
| Identity length | 0: two systems of the type never match by identity. Cap+ sends no identity the radio could check ([capacity-plus.md](capacity-plus.md) 1.3); Connect Plus's Network ID is in the block, not the identity |
| Own ID | The radio's ID on the system: 1-65535 on Cap+ and LCP, 1-16777215 on Connect Plus. Private calls to it are followed. 0, or a value too wide for the kind: the channel's DMR ID, else the radio's, when it fits; otherwise private calls are never followed |
| Fallback | The system's fallback channel and its name check |

The type's block:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | System kind: 0 Capacity Plus, 1 Linked Capacity Plus, 2 Connect Plus. 3-255: a kind this build doesn't know; the record is kept and the system is not usable. Kinds 0 and 1 are the bytes a Cap+ record held before Connect Plus came |
| 1 | 2 | Options: 0x0001 follow All Call (talkgroup 255) on every channel of the system, 0x0002 follow private calls to the own ID, 0x0004 follow every group and private call (monitor), 0x0008 follow emergency calls on any talkgroup, 0x0010 accept a CSBK whose CRC failed when the same octets failed before (restricted access systems, [capacity-plus.md](capacity-plus.md) 3.1). Connect Plus reads only 0x0002 and 0x0004: its grants carry no All Call or emergency flag and its restricted access is in the voice LCs ([connect-plus.md](connect-plus.md) 3.3, 7). 0x0020-0x8000 are reserved: written 0, kept, read as 0 |
| 3 | 1 | Loss time in seconds: the Rest Channel's (Cap+, 0 = 5, [capacity-plus.md](capacity-plus.md) 4.1) or the control channel's (Connect Plus, 0 = 2, [connect-plus.md](connect-plus.md) 4.5). Values over 65 read as 65 |
| 4 | 1 | LCP and Connect Plus: the home site, the one the radio starts on (LCP 1-15, Connect Plus 1-254); 0, a value out of range or a site with no trunked (Connect Plus: control channel) repeater: the first site programmed. Ignored on Cap+ |
| 5 | 1 | Fallback hold time in seconds, 0 = 30 |
| 6 | 2 | Connect Plus: the Network ID, bits 11-0 (1-4095; 0 = accept any network, [connect-plus.md](connect-plus.md) 3.9, 4.1). Bits 15-12: 0, kept. Ignored on Cap+ and LCP, whose blocks are 6 octets |

Every field reads as 0 when the block ends before it (a 2-octet field cut short reads as 0), and every 0 is the
default above, so a zeroed or empty block is a Cap+ system that follows only its channels' talkgroups, and a block of
the one octet 2 a Connect Plus system that accepts any network.

## 2. Repeaters

Generic entries ([channel-modes.md](channel-modes.md) 7.2) of class 0, one per repeater frequency pair, read in entry
order (the hunt order within a site). Body:

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | Repeater number. Cap+ and LCP: trunked 1-16 (the repeater of the logical slot numbers, [capacity-plus.md](capacity-plus.md) 1.2), data revert 1-253. Connect Plus: the LCN, 1-15, as the site's grants name it ([connect-plus.md](connect-plus.md) 1.2) |
| 2 | 4 | Receive Hz: the repeater's transmit frequency |
| 6 | 4 | Transmit Hz: the repeater's receive frequency, for display only; 0 = not known |
| 10 | 1 | Color code, bits 3-0. Bits 7-4: 0, kept |

| Entry field | Use |
|---|---|
| Flag bit 0 (control channel) | Cap+ and LCP: set, a trunked repeater, a candidate for the Rest Channel and the calls; clear, a data revert channel, which the radio never camps on or follows ([capacity-plus.md](capacity-plus.md) 6.1), so a zeroed entry is never used for calls. Connect Plus: set, a control channel repeater, which the hunt tries ([connect-plus.md](connect-plus.md) 1.3, 4.1); clear, a traffic repeater, used only when a grant names its LCN |
| Flag bits 4-7 | Reserved: written 0, kept |
| Group | LCP: the site number, 1-15, as the site announces it. Connect Plus: the site number, 1-254, as SLCO 9 and 10 announce it (the generic group 255 is the whole system's, so site 255 can't be stored). Ignored on Cap+ (the editor writes 0) |

An entry is skipped when its body is shorter than 11 octets, its receive frequency is 0, its repeater number is out
of range for its kind and flag, or, on LCP and Connect Plus, its site is out of range. The radio takes the first
`CP_CHANS_MAX` (32) entries that are not skipped, of every flag, over all sites; the rest are skipped. A Connect Plus
system of many sites can hold its control channel repeaters and the traffic repeaters of the sites the radio uses.

A system is **usable** when its record holds the generic header, its kind is known, and it has at least one trunked
repeater (Connect Plus: one control channel repeater) among the entries the radio takes. Nothing else is required:
the block's fields all have defaults. The Codeplug Editor also asks every Connect Plus site for a control channel
repeater, and each LCN once per site.

## 3. Channels (kind 6)

The channel tag ([channel-modes.md](channel-modes.md) 2) names the system. A channel of the kind never transmits: the tag's
flag bit 0 (transmit allowed) is written 0 and ignored, and PTT is refused on the channel whatever the tag or the
record says. Bit 2 with the fallback fields: the channel's own fallback, else the system's; kind bit 4: no fallback on
this channel. Kind bits 5-7: 0, kept. No parameter block: one found is kept byte for byte.

| Tag | The channel |
|---|---|
| On a usable system | follows the system: hunts for the Rest Channel (Connect Plus: the control channel) and follows the calls of interest, receive only |
| No system (0xFF), a system that is absent, of another type, not usable or past the systems the radio runs | **unavailable**: nothing starts, the channel is receive only on its record's frequency and PTT is refused |

The base record is the safe stand-in ([channel-modes.md](channel-modes.md) 2.3): DMR, receive only, the frequencies of
the system's first trunked (Connect Plus: control channel) repeater. The radio takes from it the name and the
talkgroups:

| Record field | Cap+ and LCP | Connect Plus |
|---|---|---|
| RX group list | The talkgroups followed: each group contact with an ID 1-254. An All Call contact, or a group contact with ID 255, follows All Call on this channel only; the system's option (1) follows it on every channel. Other contacts and IDs over 255 are skipped | The talkgroups followed: each group contact's 24-bit ID, in list order, once. The order is the priority ([connect-plus.md](connect-plus.md) 4.3). All Call and private contacts are skipped |
| Contact | A group contact with an ID 1-255 is followed too | A group contact is followed too, after the list's |
| DMR ID | The own ID when the system's own ID is 0 (1) | The same, 24 bits |

The contact is never called: the channel doesn't transmit. Cap+ talkgroups are a 256-bit set, so the RX group list
has no limit of its own beyond the record's; Connect Plus keeps up to `CNP_TG_MAX` (33) talkgroups, a full list and
the contact.

### 3.1 Fallback

A fallback channel is a plain FM or DMR channel: the system's (the header's fallback, checked against the channel's
name), or the channel's own (tag bit 2). Kind bit 4 turns it off for the channel. A fallback that is gone, renamed or
a channel of a kind is none. The system's fallback hold time (1) is how long the radio looks for the system before it
moves there; the rules are in [capacity-plus.md](capacity-plus.md).

## 4. Sharing

A system's sharing level ([channel-modes.md](channel-modes.md) 7.1, [zone-share.md](zone-share.md)):

| Level | Carried |
|---|---|
| Identity only | the type and the flags; with no identity (identity length 0) a receiver can't match the system, so its channels come in unavailable |
| Whole system | the block (6 octets, 8 on Connect Plus) and every repeater entry. There is no secret |

So a system of the type is shared whole. It fits the limits of [zone-share.md](zone-share.md) 4.2: a block of 8 octets
(at most 200), entry bodies of 11 octets (at most 64), at most 32 repeaters used (64 entries in a record), and no
parameter block (at most 64). A receiver never matches it to a system it has (no identity), so it adds the system
when an imported channel is on it. Never carried: the own ID and the fallback channels. The modes part of zone
sharing is in builds with `CONFIG_ZONE_SHARE_MODES`.
