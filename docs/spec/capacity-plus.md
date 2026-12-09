<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# MOTOTRBO Capacity Plus and Linked Capacity Plus (receive only)

A radio on a Motorola MOTOTRBO Capacity Plus (Cap+) or Linked Capacity Plus (LCP) system finds the site's Rest
Channel, stays on it while the system is idle, and follows the calls it wants to hear to the repeater slot they use.
It never transmits on the system. Motorola publishes no air interface specification for either system. The facts
here come from public reverse-engineered descriptions (SDR decoders, their issue trackers and test data) and from
Motorola's public MOTOTRBO System Planner; the maintainers' provenance record lists the sources per section.

Everything below the PDU layer is standard ETSI TS 102 361-1 and -2: BS-sourced repeater bursts, the CACH, BPTC,
CSBK and LC framing, the voice superframe. Only the PDUs with the Motorola feature set ID and the trunking procedure
are proprietary. The Tier III follower ([dmr-trunking.md](dmr-trunking.md)) is a different protocol: none of its
PDUs appear on a Cap+ system.

| Section | Topic |
|---|---|
| 1 | Overview: Rest Channel, logical slot numbers, what the codeplug must give |
| 2 | Telling Cap+ and LCP from other systems on air |
| 3 | PDUs: carriers and checks, then each PDU |
| 4 | Procedures and timing |
| 5 | Linked Capacity Plus |
| 6 | Data revert, Connect Plus, IP Site Connect, Capacity Max: recognize only |
| 7 | Test vectors |
| 8 | Open questions |

Confidence marks used in the tables:

| Mark | Meaning |
|---|---|
| C | Confirmed: two or more independent decoders agree and captured PDUs fit |
| S | Single source, or one decoder plus captures, no contradiction |
| U | Unknown or disputed; do not depend on it |

## 1. Overview

### 1.1 The system

A Cap+ site is a set of MOTOTRBO repeaters on different frequencies, linked by Ethernet, each in normal BS-sourced
repeater mode with its two TDMA slots. There is no dedicated control channel and no grant. Idle radios all sit on one
slot of one repeater, the **Rest Channel**. Every new call starts on the Rest Channel. At the start of a call the Rest
Channel repeater picks an idle slot as the new Rest Channel, tells the radios on the old one, and the old Rest Channel
becomes the call's traffic channel. Radios not in the call move to the new Rest Channel. When every other slot is
busy, the Rest Channel stays where it is and carries the call.

| Fact | Value | Mark |
|---|---|---|
| Voice (trunked) repeaters per site | up to 8 in later releases (6 in the 2012 planner), so up to 16 logical slots | C |
| Data revert repeaters per site | up to 12 (the site total of trunked plus revert is capped, 12 in later brochures) | S |
| Radio IDs | 1 to 65535 (16 bits) | C (Motorola) |
| Talkgroup IDs | 1 to 254 (8 bits) | C (Motorola) |
| All Call | talkgroup 255 | S (Motorola) |
| LCP sites | up to 15 | C (Motorola) |
| Color code | per repeater; repeaters of one site may differ | S (Motorola) |
| Frequencies on air | never broadcast; the radio must be programmed with every trunked repeater | C |

The last row is confirmed three ways: no decoder finds a frequency in any Cap+ PDU, every decoder asks its user for a
slot-to-frequency table, and Motorola states that a radio must be programmed with all trunked and revert channels and
reprogrammed when a repeater is added.

### 1.2 Logical slot numbers

Every slot of every trunked repeater has a **logical slot number (LSN)**, 1-based:

| Quantity | Rule |
|---|---|
| LSN of repeater r (1-based), slot s (1 or 2) | 2 x (r - 1) + s |
| Repeater of LSN n | (n - 1) / 2 + 1, integer division |
| Slot of LSN n | ((n - 1) mod 2) + 1 |

So LSN 1 and 2 are repeater 1 slots 1 and 2, LSN 9 is repeater 5 slot 1. Mark C (three decoders, and captures where
a call on LSN 1 runs while the Rest Channel is LSN 2 of the same repeater).

The repeater number r is the repeater's position in the system's channel numbering, not a frequency. Systems are
usually numbered in frequency list order, but the radio cannot learn the numbering from the air. The codeplug stores
the number with each frequency pair (section 1.3).

### 1.3 What the codeplug must give

| Item | Per | Notes |
|---|---|---|
| System kind | system | Cap+ or LCP |
| Trunked repeaters | site | repeater number (1-8, 1-16 tolerated), receive frequency (the repeater's transmit), color code. The transmit frequency can be stored for display only |
| Site number | site, LCP only | 1-15, as the site announces it (sections 3.3, 3.4) |
| Neighbor sites | site, LCP only, optional | the radio also learns them from the air (3.3) |
| Own radio ID | system | 1-65535; private calls to it are heard (4.4) |
| Talkgroups listened to | system (Cap+) or site (LCP) | 1-254, each with a listen flag; all-call on/off; follow every talkgroup (monitor) on/off |
| Data revert frequencies | site, optional | only so the radio can ignore them (6.1) |
| Rest Channel loss time | system | default in 4.1 |

The codeplug holds these as a MOTOTRBO trunked system of kind 0 (Cap+) or 1 (LCP)
([mototrbo-trunked-codeplug.md](mototrbo-trunked-codeplug.md)).

The system sends no system identity the radio could check (no network or system code). A system is identified only by
its frequencies, color codes and, for LCP, site numbers. Two systems sharing a frequency and color code cannot be told
apart; Motorola requires unique frequency and color code pairs between overlapping systems.

## 2. Telling Cap+ and LCP from other systems on air

| Heard | Means | Mark |
|---|---|---|
| CSBK with FID 0x10, opcode 0x3E (octet 0 = 0xBE) | Cap+ or LCP System Status CSBK (3.2) | C |
| CSBK with FID 0x10, opcode 0x3B (octet 0 = 0xBB) | Cap+ or LCP neighbor/site CSBK (3.3); seen on LCP and on multi-site Cap+ | C |
| Short LC with SLCO 15 and first data octet 0x10 | Cap+ or LCP rest channel short LC (3.4) | C |
| CSBK FID 0x10, opcode 0x19 or other Capacity Max opcodes; short LC SLCO 14 | Capacity Max, not Cap+ (6.4) | S |
| CSBK FID 0x06; short LC SLCO 9 or 10 | Connect Plus (6.2) | C |
| CSBK FID 0x00 Aloha (C_ALOHA), short LC SLCO 2 or 3 | ETSI Tier III ([dmr-trunking.md](dmr-trunking.md)) | C |
| Voice LCs with FID 0x10 but none of the above | conventional MOTOTRBO repeater or IP Site Connect (6.3) | S |

Notes:

- Capacity Max also sends SLCO 15 short LCs, whose first data octet is the top of a 12-bit channel number. Channel
  numbers 0x100-0x10F make it read 0x10. A short LC alone therefore never confirms Cap+: confirm with one System
  Status or neighbor CSBK (good CRC), as the Tier III engine confirms with an Aloha.
- When idle, a Cap+ site transmits nothing but the Rest Channel beacon: a burst of System Status CSBKs (both slots of
  the Rest Channel repeater) every beacon interval. On LCP one more burst follows every fifth beacon (5.1); that it
  carries the neighbor CSBK is likely but not confirmed. All other repeaters are dekeyed.
- A Tier III hunt on a Cap+ frequency sees good CSBKs with FID 0x10 and no Aloha, and reports the other FID
  ([dmr-trunking.md](dmr-trunking.md) 6.1). That report is the cue to offer Cap+.

## 3. PDUs

### 3.1 Carriers and checks

| PDU | Carried in | Integrity check |
|---|---|---|
| System Status CSBK (0x3E) | CSBK burst (data type 3), either slot | CRC-CCITT, standard CSBK mask 0xA5A5 |
| Neighbor CSBK (0x3B) | CSBK burst | same |
| Preamble CSBK (0x3D, FID 0x10) | CSBK burst | same; fails on systems with restricted access (below) |
| Other FID 0x10 CSBKs (3.7) | CSBK burst | same |
| Rest channel short LC | CACH short LC, 4 fragments | standard short LC CRC-8, no mask |
| Voice LC header | voice LC header burst | standard RS(12,9), header mask 0x969696 |
| Voice terminator | terminator with LC | standard RS(12,9), terminator mask 0x999999 |
| Embedded LC | voice bursts B-E | standard 5-bit checksum |

All 28 CSBKs marked "CRC good" in section 7 and both short LCs pass these exact standard checks. The
modem's existing CSBK and short LC delivery (CRC checked against the standard masks) therefore carries Cap+ unchanged.

No Cap+ PDU uses an MBC (multi-block CSBK with header and continuation blocks) or a data header. Long System Status
messages are split across several ordinary single CSBKs instead (3.2.3).

**Restricted access (RAS).** Systems with Motorola's restricted access feature fold a key-derived value into the CRC
or checksum, so their PDUs fail the standard checks. Decoders see this most on the preamble CSBK, voice LCs and
embedded LCs. The existing Accept invalid CRC rule (the same octets failing repeatedly,
[dmr-trunking.md](dmr-trunking.md) 6) is the only way to follow such a system; the radio stays listen-only anyway.

Octets below are numbered from 0 as the modem delivers them; bit 7 is the most significant and first on air.

### 3.2 System Status CSBK (opcode 0x3E, FID 0x10)

Motorola calls it the System Status CSBK. The Rest Channel repeater sends it on both slots as its beacon while idle
and continuously while any call is active on the site. A traffic channel repeater sends it on a slot it has free, and
on the call's slot when the call ends (4.5). It carries the current Rest Channel and every active call on the site.

#### 3.2.1 Header octets

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0 | 7 | Last block flag: 1 in every fragment, so it does not mark the end of a fragmented message | C |
| 0 | 6 | Protect flag: 0 | C |
| 0 | 5-0 | Opcode 0x3E | C |
| 1 | 7-0 | FID 0x10 | C |
| 2 | 7-6 | Fragment position: 3 only fragment, 2 first, 0 middle, 1 last | C |
| 2 | 5 | Slot this CSBK is sent on: 0 slot 1, 1 slot 2 | C |
| 2 | 4-0 | Rest Channel LSN, 1-16. Bit 4 is set only for LSN 16; LSN 10 (01010) has been captured | C (bits 3-0), S (bit 4) |
| 3-9 | | Activity payload, 7 octets (3.2.2, 3.2.3) | |
| 10-11 | | CRC | C |

The Rest Channel LSN appears in every fragment, so any single System Status CSBK gives the current Rest Channel.

#### 3.2.2 Activity payload

The payload is a byte stream of variable length. It is built from these parts, in this order, each present as
described. Unused octets after the end are 0.

| Part | Size | Content | Mark |
|---|---|---|---|
| Group bitmap, LSN 1-8 | 1 octet, always present | bit 7 = LSN 1 ... bit 0 = LSN 8; 1 = a group call is active on that LSN | C |
| Group IDs, LSN 1-8 | 1 octet per bit set above | the talkgroup (8 bits) of each active LSN, in increasing LSN order | C |
| Group bitmap, LSN 9-16 | 1 octet, always present | bit 7 = LSN 9 ... bit 0 = LSN 16 | C (two decoders, one capture with LSN 9 active) |
| Group IDs, LSN 9-16 | 1 octet per bit set above | as above | C |
| Individual call flag | 1 octet, always present | 0x00: no individual calls, the payload ends here. Nonzero (bit 7 set; 0x80 and 0x90 captured): an individual section follows | S |
| Individual bitmap, LSN 1-8 | 1 octet, present when the flag is nonzero | bit 7 = LSN 1 ... bit 0 = LSN 8; 1 = an individual (private voice or individual data) call is active on that LSN | S (two decoders and captures) |
| Individual IDs, LSN 1-8 | 2 octets per bit set above | the call's target radio ID (16 bits, high octet first), in increasing LSN order | S |
| Next octet | 1 octet | always 0x00 in captures. Assumed to be the individual bitmap for LSN 9-16 (then 2 octets per set bit), by analogy with the group part; no capture shows it nonzero | U |

Rules for the reader:

- An LSN set in neither bitmap and not equal to the Rest Channel LSN is idle.
- The talkgroup in a group entry is the call's destination. 255 is All Call.
- An individual entry names the called radio, not the caller. The status cannot tell private voice from individual
  data; the radio learns which on the traffic channel (4.4).
- No captured status sets the same LSN in a group and an individual bitmap.
- The flag octet's bit 4 (0x90 against 0x80) was captured on one system, alternating between the two slots' copies of
  the same status; its meaning is unknown. Treat any nonzero flag as "individual section follows".
- The Rest Channel LSN can coincide with a busy LSN only when every slot is busy (1.1).

#### 3.2.3 Fragmentation and reassembly

When the payload is longer than 7 octets, the status is sent as a sequence of CSBKs: one with position 2 (first),
zero or more with position 0 (middle), one with position 1 (last).

| Rule | Mark |
|---|---|
| The payload is octets 3-9 of the first fragment followed by octets 3-9 of each later fragment, in order | S (one decoder reassembles; captures decode correctly with it) |
| Fragments are sent in consecutive bursts on one slot. Both slots of a repeater may each send their own complete sequence with the same content, interleaved in time, so fragments are reassembled per slot (using the slot they arrived on; octet 2 bit 5 agrees) | S |
| Octet 2 of every fragment carries the same Rest Channel LSN | S |
| A sequence is at most 7 fragments (first, up to 5 middle, last); a decoder caps it there. Longest captured: 2 | U |
| A first fragment drops any incomplete sequence on its slot. A middle or last fragment with no first fragment before it on that slot is dropped. A fragment with a bad CRC drops the sequence. An only fragment (position 3) is complete by itself | design rule |

Where a fragment is lost, the radio still has the Rest Channel LSN from any fragment, and the first fragment's group
entries that fit in it. It must not guess an ID that falls in a missing fragment.

### 3.3 Neighbor and site CSBK (opcode 0x3B, FID 0x10)

Sent on multi-site systems (LCP, and Cap+ systems that decoders label multi-site). It gives the site's own number,
its Rest Channel and, for up to six neighbor sites, each neighbor's number and current Rest Channel LSN.

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0 | | 0xBB (last block 1, protect 0, opcode 0x3B) | C |
| 1 | | FID 0x10 | C |
| 2 | 7-6 | Fragment position, as 3.2.1; only 3 (only fragment) captured | S |
| 2 | 5 | Slot this CSBK is sent on | C |
| 2 | 4-0 | This site's Rest Channel LSN | C |
| 3 | 7 | Unknown flag, labeled "beacon" or "asynchronous" by decoders; captured both 0 and 1 from one site | U |
| 3 | 6-3 | This site's number, 1-15 | C |
| 3 | 2-0 | Number of neighbor entries, 0-6 (7 read as 6) | C |
| 4-9 | | Neighbor entries, one octet each, in order; entries past the count are 0 | C |
| entry | 7-4 | Neighbor site number | C |
| entry | 3-0 | Neighbor's Rest Channel LSN (4 bits, so 1-15) | S |
| 10-11 | | CRC | C |

The neighbor Rest Channel LSN in a capture does not always match what that neighbor itself announces at the same time;
it may lag. Treat it as a hint for where to look first (5.2), never as authoritative.

### 3.4 Rest channel short LC (SLCO 15)

Sent in the CACH of every keyed Cap+ repeater, traffic channels included. It is the only Rest Channel source on a
repeater whose two slots both carry calls.

The short LC is 28 bits: SLCO (4 bits), then three data octets d0 d1 d2, then the CRC-8.

| Part | Bits | Field | Mark |
|---|---|---|---|
| SLCO | 4 | 15 | C (three decoders) |
| d0 | 7-0 | 0x10 (the Motorola FID) | C |
| d1 | 7-5 | unknown, 0 in captures | U |
| d1 | 4-0 | Rest Channel LSN. Two decoders read bits 3-0, one bits 4-0; take bits 4-0 as in 3.2.1 | C (3-0), S (4) |
| d2 | 7-3 | Site number. One decoder reads bits 7-3, another bits 5-3; captures show 1 (d2 = 0x08) | S |
| d2 | 2-0 | unknown, 0 in captures | U |

A short LC takes four bursts to arrive (120 ms), and on a busy site the Rest Channel can move again meanwhile: decoders
report that the short LC lags the System Status. When both are fresh and disagree, the System Status wins.

### 3.5 Preamble CSBK (opcode 0x3D, FID 0x10)

The standard preamble CSBK (TS 102 361-2) with FID 0x10, sent before data on the Rest Channel or a traffic channel.

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0 | | 0xBD | C |
| 1 | | FID 0x10 | C |
| 2 | 7 | 1 = data follows, 0 = CSBK follows | S |
| 2 | 6 | 1 = group target, 0 = individual | S |
| 3 | | blocks to follow | S |
| 4-6 | | target: a group ID in octet 6 (octets 4-5 zero); an individual ID in octets 5-6 | S |
| 7 | 3-0 | Rest Channel LSN | S (one decoder; one capture fits) |
| 8-9 | | source radio ID, 16 bits | S |

A receive-only voice radio uses it only as a sign that a data call is starting (4.3).

### 3.6 Voice link control

Calls on traffic channels are ordinary DMR voice calls: voice LC header, superframes with embedded LC, terminator
with LC. The LCs use FID 0x10 and these FLCO values. FID 0x00 standard group (FLCO 0) and unit-to-unit (FLCO 3) LCs
must also be accepted, with the standard layout.

| FLCO | Where seen | Meaning | Mark |
|---|---|---|---|
| 0x00 | header, embedded, terminator | group voice, standard layout: service options octet 2, talkgroup octets 3-5, source octets 6-8. On Cap+ the IDs fit in 8 and 16 bits; octets 3-4 and 6 are 0 | C |
| 0x03 | header, terminator | private (unit-to-unit) voice, standard layout | S |
| 0x04 | header | group voice at call set-up, carrying the new Rest Channel (layout below) | C (two decoders, one capture) |
| 0x07 | header | private voice at call set-up, carrying the new Rest Channel | S (one decoder, one capture with a good RS check) |
| 0x20 | embedded | FLCO 0x00 with bit 5 set: the restricted access variant; standard layout | C |
| 0x23 | embedded | FLCO 0x03 with bit 5 set | S |

A single-site system has been observed to use FLCO 0x00 only; another uses 0x04 and 0x07 headers. The radio must
take both.

Layout of FLCO 0x04 and 0x07 (9 LC octets; octets 9-11 the RS parity):

| Octet | Bits | FLCO 0x04 (group) | FLCO 0x07 (private) | Mark |
|---|---|---|---|---|
| 0 | 7 | protect flag 0 | same | C |
| 0 | 5-0 | 0x04 | 0x07 | C |
| 1 | | FID 0x10 | same | C |
| 2 | | service options (below) | same | C |
| 3 | | 0 in captures; meaning unknown | 0 in captures | U |
| 4 | | 0 in captures; meaning unknown | target radio ID, high octet | S |
| 5 | | talkgroup | target radio ID, low octet | C (group), S (private) |
| 6 | 7-5 | 0 in captures | same | U |
| 6 | 4-0 | Rest Channel LSN after this call took the old one; 0 = none given | same | C |
| 7-8 | | source radio ID, 16 bits (0 seen in one group capture) | source radio ID | C |

Service options octet:

| Bit | Meaning | Mark |
|---|---|---|
| 7 | emergency | C (standard) |
| 6 | privacy (encrypted voice) | C (standard) |
| 5 | disputed: one decoder reads "call can be interrupted" (Motorola's transmit interrupt), another reads "IP Site Connect or conventional, not Cap+". Captured set on a Cap+ system with transmit interrupt | U |
| 4 | disputed: one decoder reads "interruptible", another "repeated frames for the interrupt back channel" | U |
| 3 | broadcast | C (standard) |
| 2 | open voice call mode | C (standard) |
| 1-0 | priority | C (standard) |

The radio uses bits 7 and 6 only.

### 3.7 Other FID 0x10 CSBKs

None of these matter to a receive-only voice follower. They are listed so that the radio counts them as known and
ignores them, rather than as noise or another system.

| Octet 0 | Opcode | What decoders call it | Notes | Mark |
|---|---|---|---|---|
| 0x9F | 0x1F | call alert | | U (layout) |
| 0xA0 | 0x20 | call alert acknowledgement | | U (layout) |
| 0xA9 | 0x29 | enhanced data revert window announcement | octets 3-4 target radio (0 = none), 5 window, 6 superframe, 7 0xFC, 8-9 0 | S |
| 0xAA | 0x2A | enhanced data revert window grant | octets 3-4 target radio, 5 window, 6 superframe | S |
| 0xBA | 0x3A | unknown; octet 2 has the same fragment, slot and Rest Channel fields as 0x3E | captured on a Cap+ Rest Channel | U |
| 0xBC | 0x3C | unknown | | U |

## 4. Procedures and timing

The receive engine follows the Tier III engine's pattern ([dmr-trunking.md](dmr-trunking.md) 6): the radio core feeds
it CSBKs, short LCs, voice LCs and sync activity per slot, and polls it for "tune to repeater r, listen to slot s (or
both)". It never transmits, so there is no access side. The DMR call layer plays a call from its FLCO 0x04/0x07
header, read as the group (0x00) or private (0x03) voice LC with the octets of open question 8 cleared (3-4 or 3, and
6). The radio core (`radio/radio_capplus.c`) doesn't use the system's fallback channel yet.

### 4.1 Timers and constants

| Name | Value | Basis |
|---|---|---|
| Beacon interval | about 2 s on observed systems; set by the system's technician | observed (two reports, one system each); Motorola recommends keeping the default |
| Beacon length | a few bursts (one or two CSBKs per slot) | observed: decoders struggle to sync on it |
| Rest Channel loss time | default 5 s, from the codeplug | design value. Motorola: the radio's lost detection interval is longer than the repeater's beacon interval. 5 s covers two beacons at 2 s |
| Hunt dwell, keyed repeater | 150 ms | design value: a keyed Cap+ repeater shows a short LC (120 ms) or a CSBK within this |
| Hunt dwell, quiet repeater | 60 ms of no sync | design value: carrier check only |
| Idle dwell on a candidate | Rest Channel loss time | design value: to catch one beacon |
| Call hang time | set by the system (often a few seconds; near zero allowed) | Motorola; not on air |
| Traffic slot inactivity | 1 s with no burst of any kind on the followed slot, after the hang time ended | design value |
| Status confirmation | one good System Status CSBK (any fragment) | design value |

The "design value" rows are this spec's choices, not observed facts; host tests should use them through named
constants.

### 4.2 Finding the Rest Channel (hunt)

The candidates are the site's programmed trunked repeaters, the last known Rest Channel's repeater first, then the
next repeater numbers in order (idle systems have been observed to move the Rest Channel to the next LSN, wrapping to
1, without announcing it). On LCP the current site's repeaters come first (5.2).

1. **Active pass.** Tune each candidate for the keyed dwell. A good System Status CSBK, a rest channel short LC
   confirmed per section 2, or an FLCO 0x04/0x07 header with a nonzero Rest Channel LSN gives the Rest Channel: tune
   to its repeater and camp. A repeater with no sync is left at once.
2. **Idle pass.** When no repeater is keyed, the system is idle and only the Rest Channel beacons. Stay on each
   candidate, last known first, for the idle dwell; a beacon gives the Rest Channel.
3. Repeat. A whole pass with nothing heard is "no system" for the user.

Bursts with another color code than the repeater's programmed one are ignored throughout.

### 4.3 On the Rest Channel (camped)

The radio listens to both slots of the Rest Channel repeater: the System Status comes on both, and a call starts on
the Rest Channel's slot.

| Heard | Action |
|---|---|
| System Status (any fragment) or rest channel short LC naming another LSN | tune to that LSN's repeater (if it is the same repeater, only the slot changes) |
| System Status naming a call of interest (4.4) on another LSN | follow it: tune to its repeater, listen to its slot |
| Voice LC header, or late entry from the embedded LC, on the Rest Channel's slot, for a call of interest | the Rest Channel has become this call's traffic channel: follow it on this slot |
| Same, for a call not of interest | go to the new Rest Channel: the header's Rest Channel LSN (FLCO 0x04/0x07), else the next System Status on the other slot or the short LC |
| Preamble CSBK or data header on the Rest Channel's slot | a data call has taken the slot: go to the new Rest Channel as above |
| Any good Cap+ PDU from this repeater | restart the loss timer |
| Nothing good for the loss time | hunt (4.2) |

The Rest Channel moves at every call start, on interference, before the repeater sends its station ID (CWID), and
when its repeater fails.

### 4.4 Deciding to follow a call

| Call | Followed when |
|---|---|
| Group, talkgroup 1-254 | the talkgroup is listened to, or monitor is on |
| Group 255 (All Call) | all-calls are on |
| Group, emergency (service options bit 7, known only from the voice LC) | as the system's emergency setting says |
| Individual entry in the System Status | the target is the radio's own ID and private calls are on; on the traffic channel, a voice LC confirms voice. Individual data (a data header, no voice) is left at once |
| Private voice LC (FLCO 0x03, 0x07, 0x23) | the target is the radio's own ID, or monitor is on |

Motorola's priority when several calls qualify: emergency of interest, All Call, the transmit talkgroup, then the
receive list in its order. A radio already in a call leaves it only for an All Call or an emergency of interest.

### 4.5 On the traffic channel (following)

The radio listens to one slot of the call's repeater.

| Heard on the followed slot | Result |
|---|---|
| Voice sync, data sync or idle bursts during the hang time, voice LCs of the call | the call stays alive |
| A new talker's LC with the same destination | same call, show the new source |
| System Status CSBKs (the repeater broadcasts the site's status after the hang time) | the call has ended: if the status lists a call of interest on another LSN, follow it; else go to the Rest Channel it names |
| Terminator | the over ended; stay for the hang time, which ends with the System Status above or the inactivity timeout |
| Nothing for the traffic slot inactivity time | return to the last known Rest Channel and confirm it as in 4.3, else hunt |

Bursts on the other slot are another call; ignore them, but a System Status or short LC heard there updates the Rest
Channel LSN. Cap+ sends no channel clear PDU: the end of a call is the System Status or silence.

When the hang time is zero, each over of a conversation may land on a different slot. The radio finds the next over
through the System Status on the Rest Channel, like any new call.

### 4.6 Loss and recovery

| Situation | Action |
|---|---|
| Rest Channel beacon missed for the loss time | hunt; the next LSN first (silent rotation) |
| All slots busy | the Rest Channel stays on a busy slot; the radio stays on it and reads the Rest Channel from the short LC or the other slot's System Status |
| A short LC disagrees with a fresh System Status | the System Status wins |
| System Status names an LSN with no programmed repeater | count it, show the missing repeater number to the user, keep listening where the radio is |
| One fragment of a status lost | use the Rest Channel LSN; follow nothing whose ID was in the lost part |

## 5. Linked Capacity Plus

### 5.1 Differences from Cap+

| Topic | LCP | Mark |
|---|---|---|
| Sites | up to 15, each trunking its own repeaters exactly like a Cap+ site; LSNs, Rest Channel and System Status are per site | C (Motorola) |
| Talkgroups | local (one site) or wide area (a configured set of sites). A wide area call starts at every associated site at once, on each site's own Rest Channel | C (Motorola) |
| Private calls | start at all sites, then after about 400 ms continue only at the (at most two) sites of the two radios | S (Motorola) |
| Rest Channel PDUs | System Status (3.2) and rest channel short LC (3.4) as on Cap+, with the site number in the short LC | C |
| Site identity | neighbor CSBK (3.3) and short LC give the site number | C |
| Group set-up LC | FLCO 0x04 with the Rest Channel LSN, used by wide area calls | C |
| Beacons | the roaming beacon interval is five times the lost detection beacon interval; one burst is added after every fifth beacon | C (Motorola) |
| Receive lists | per site in Motorola radios | C (Motorola) |

A Cap+ radio works on one LCP site as a Cap+ radio. So the Cap+ follower of section 4 is the LCP follower on one site,
and LCP adds only site selection.

### 5.2 Site selection

The radio is on one site at a time (its home site) and follows section 4 there. It changes site by signal strength,
with the existing roaming engine's rules ([dmr-roaming.md](dmr-roaming.md)), using the neighbor list:

- Candidate sites are the home site's neighbors, learned from the neighbor CSBK (3.3), else from the codeplug.
- A candidate's Rest Channel LSN from the home site's neighbor CSBK says which of its repeaters to try first.
- A candidate is accepted on a good System Status or neighbor CSBK whose site number (3.3) or short LC site number
  (3.4) matches, on a programmed frequency with the programmed color code.
- While receiving a call of interest the radio does not change site. A wide area call lost by fading is joined again
  by late entry on the new site, if that site is associated with the talkgroup.

## 6. Recognize only (out of scope)

### 6.1 Data revert channels

Data revert repeaters carry only data from radios to an application server. Both slots of a revert repeater are revert
channels, and they are never in the trunked list. They send ordinary data and the enhanced data revert window CSBKs
(3.7). In LCP their channel numbers are 33-253. The radio never camps or follows there. If a programmed data revert
frequency is heard during a hunt, it is skipped.

### 6.2 Connect Plus

A different Motorola trunked system with a dedicated control channel: CSBKs with FID 0x06 and short LCs SLCO 9
(traffic channel) and 10 (control channel). The engine reports "Connect Plus, not supported" and does not camp.

### 6.3 IP Site Connect and conventional MOTOTRBO

Conventional repeaters, linked or not, sending voice LCs with FID 0x10 and full 24-bit IDs, and no System Status or
rest channel short LC. A Cap+ system record pointed at one never camps; the hunt reports "no Cap+ system". These are
used as ordinary DMR repeater channels.

### 6.4 Capacity Max

Motorola's ETSI Tier III derived system with FID 0x10 CSBKs (an Aloha on opcode 0x19 among others) and SLCO 14/15
activity updates. Not a Cap+ system (section 2); out of scope here.

## 7. Test vectors

All hex is octets as the modem delivers them. CSBKs include their CRC (octets 10-11); every CSBK marked "CRC good"
here passes the standard CSBK check with mask 0xA5A5, verified independently for this spec. Slot is the slot bit of
octet 2 (0 = slot 1).

### 7.1 System Status, single CSBK

| Id | Octets | Decoded |
|---|---|---|
| V1 | BE 10 C1 00 00 00 00 00 00 00 35 7D | slot 1, Rest LSN 1, no calls |
| V2 | BE 10 E1 00 00 00 00 00 00 00 4E 15 | slot 2, Rest LSN 1, no calls |
| V3 | BE 10 C2 80 01 00 00 00 00 00 13 51 | slot 1, Rest LSN 2; LSN 1 group call to talkgroup 1 |
| V4 | BE 10 E2 80 01 00 00 00 00 00 68 39 | slot 2, same as V3 |
| V5 | BE 10 E1 40 03 00 00 00 00 00 5D 19 | slot 2, Rest LSN 1; LSN 2 talkgroup 3 |
| V6 | BE 10 C1 40 03 00 00 00 00 00 26 71 | slot 1, same as V5 |
| V7 | BE 10 E2 80 03 00 00 00 00 00 E3 79 | slot 2, Rest LSN 2; LSN 1 talkgroup 3 |
| V8 | BE 10 EA 80 66 80 6A 00 00 00 F2 13 | slot 2, Rest LSN 10; LSN 1 talkgroup 102; LSN 9 talkgroup 106 (LSN 9-16 bitmap) |
| V9 | BE 10 C1 00 00 80 40 02 8D 00 7A 95 | slot 1, Rest LSN 1; flag 0x80; LSN 2 individual call to radio 653 |
| V10 | BE 10 E4 00 00 80 20 52 09 00 99 03 | slot 2, Rest LSN 4; flag 0x80; LSN 3 individual call to radio 21001 (a private voice call, see V28) |
| V11 | BE 10 E2 00 00 80 80 30 39 00 03 20 | slot 2, Rest LSN 2; flag 0x80; LSN 1 individual call to radio 12345 (individual data) |
| V12 | BE 10 C2 00 00 90 80 30 39 00 7C 12 | slot 1, as V11 with flag 0x90 |
| V13 | BE 10 C2 00 00 80 80 30 39 00 78 48 | slot 1, as V11 |
| V14 | BE 10 E4 20 14 00 00 00 00 00 74 78 | slot 2, Rest LSN 4; LSN 3 talkgroup 20 |

### 7.2 System Status, fragmented

| Id | Octets | Decoded |
|---|---|---|
| V15a | BE 10 85 80 3C 00 80 10 00 01 CD 2C | slot 1, first fragment, Rest LSN 5 |
| V15b | BE 10 45 00 00 00 00 00 00 00 C7 91 | slot 1, last fragment, Rest LSN 5 |
| V15 | payload 80 3C 00 80 10 00 01 00 00 00 00 00 00 00 | LSN 1 talkgroup 60; flag 0x80; LSN 4 individual call to radio 1. The ID ends exactly at the first fragment's end; the trailing 0 octet (3.2.2 "next octet") is in the last fragment |
| V16a | BE 10 A5 80 3C 00 80 10 00 01 B6 44 | slot 2, first fragment, same status as V15, sent interleaved with V15a/V15b |
| V16b | BE 10 65 00 00 00 00 00 00 00 BC F9 | slot 2, last fragment |
| V17a | BE 10 A4 80 3C 00 80 60 00 01 29 9F | slot 2, first fragment, Rest LSN 4 |
| V17b | BE 10 44 01 DD 00 00 00 00 00 D2 D4 | slot 1, last fragment, Rest LSN 4 |
| V17 | payload 80 3C 00 80 60 00 01 01 DD 00 ... | LSN 1 talkgroup 60; flag 0x80; LSN 2 radio 1, LSN 3 radio 477. V17a and V17b were captured on different slots (the matching fragments of the other slot were not captured); both slots carried the same status, so the content is right, but a per-slot reassembler must not join them. Use V17 for payload parsing tests and V17a + V17b as the "fragments from different slots are not joined" test |
| V18 | BE 10 A6 88 09 17 00 80 40 01 4A 52 | slot 2, first fragment only, Rest LSN 6: LSN 1 talkgroup 9, LSN 5 talkgroup 23, flag 0x80, LSN 2 individual, its ID's high octet 0x01 here and its low octet in the uncaptured last fragment (decoders showed radio 477). Test: no ID is reported for LSN 2 until the last fragment comes |

### 7.3 Neighbor CSBK

| Id | Octets | Decoded |
|---|---|---|
| V19 | BB 10 E1 0A 21 31 00 00 00 00 A9 3C | slot 2, Rest LSN 1; site 1; 2 neighbors: site 2 (Rest LSN 1), site 3 (Rest LSN 1) |
| V20 | BB 10 C1 0A 21 31 00 00 00 00 D2 54 | slot 1, same as V19 |
| V21 | BB 10 E2 12 11 31 00 00 00 00 EA 13 | slot 2, Rest LSN 2; site 2; neighbors site 1 (LSN 1), site 3 (LSN 1) |
| V22 | BB 10 C2 1A 11 21 00 00 00 00 06 8C | slot 1, Rest LSN 2; site 3; neighbors site 1 (LSN 1), site 2 (LSN 1) |
| V23 | BB 10 E2 9A 11 21 00 00 00 00 D6 1D | slot 2, as V22 with the unknown octet 3 bit 7 set |

V19-V23 and V1-V7 come from one decoder's test set and probably from one multi-site system.

### 7.4 Unknown CSBK 0x3A (CRC good)

| Id | Octets |
|---|---|
| V24 | BA 10 C1 3B 61 11 51 00 00 00 3D D6 |
| V25 | BA 10 E1 3B 61 11 51 00 00 00 46 BE |

Captured on a Rest Channel (LSN 1) between System Status CSBKs. Test: counted as a known Cap+ PDU, no state change.

### 7.5 Rest channel short LC

Written as SLCO, d0, d1, d2, then the CRC-8 octet.

| Id | SLCO | d0 d1 d2 | CRC-8 | Decoded |
|---|---|---|---|---|
| V26 | F | 10 04 08 | 1C | Rest LSN 4, site 1 (CRC good) |
| V27 | F | 10 05 08 | 09 | Rest LSN 5, site 1 (CRC good) |
| V26x | F | 10 04 00 | 1C | the same CRC as V26 with d2 changed: fails, must be dropped |

### 7.6 Voice LCs

LC octets 0-8 and RS parity octets 9-11.

| Id | Octets | Kind | Decoded |
|---|---|---|---|
| V28 | 07 10 00 00 52 09 04 52 0A 50 ED 7F | header, RS good with mask 0x969696 | private voice set-up, target 21001, source 21002, new Rest LSN 4, service options 0 |
| V29 | 04 10 00 00 00 66 0A 00 00 70 35 97 | header; parity does not pass the standard check (restricted access suspected) | group voice set-up, talkgroup 102, new Rest LSN 10, source 0. Use the LC octets for a layout test only |
| V30 | 00 10 60 00 00 14 00 42 AB 23 8A 2A | terminator; parity fails the standard check (restricted access) | group voice, talkgroup 20, source 17067, service options 0x60 (privacy, bit 5) |
| V31 | 20 10 60 00 00 14 00 42 AB | embedded LC (9 octets, checksum not captured) | FLCO 0x20 variant of V30: talkgroup 20, source 17067 |

### 7.7 Preamble CSBK (restricted access, CRC fails)

| Id | Octets | Decoded |
|---|---|---|
| V32 | BD 10 80 02 00 02 8D 01 00 01 E6 41 | data follows, individual, 2 blocks, target 653, Rest LSN 1, source 1. The CRC fails the standard check (the site uses restricted access): use as a layout test with the accept invalid CRC path only |

### 7.8 Sequences for engine tests

| Test | Feed | Expect |
|---|---|---|
| Camp from idle | V1, V2 on repeater 1 | camped, Rest LSN 1 |
| Rest moves | camped on LSN 1, then V3 | retune to repeater 1 slot 2 (same repeater, slot change) |
| Follow on status | camped, talkgroup 3 listened to, V5 | follow repeater 1 slot 2 (LSN 2). With V7 instead (Rest LSN 2, call on LSN 1): follow repeater 1 slot 1 |
| Not of interest | talkgroup 3 not listened to, V7 | stay on Rest LSN 2 |
| LSN 9-16 | talkgroup 106 listened to, V8 | follow repeater 5 slot 1 |
| Private | own ID 21001, private on, V10 | follow repeater 2 slot 1; V28 there confirms voice |
| Individual data | own ID 12345, V11 | follow repeater 1 slot 1; a data header there, no voice LC: return to Rest LSN 2 |
| Fragments | V15a, V16a, V15b, V16b in that order | two complete statuses, one per slot, both "LSN 1 talkgroup 60, LSN 4 radio 1" |
| Wrong-slot fragment | V17a then V17b | no status completed from them; Rest LSN 4 taken from each |
| Header on rest slot | camped, Rest LSN 3 (repeater 2 slot 1), private calls off, V28 on slot 1 | the slot became a traffic channel: go to Rest LSN 4 (repeater 2 slot 2) per the header's octet 6 |
| Neighbor | LCP site 1 home, V19 | neighbors 2 and 3 learned with Rest LSN 1 each |

## 8. Open questions

1. LSN 9-16 individual calls: the layout after the LSN 1-8 individual IDs (3.2.2, last row) is a guess; no capture
   shows it nonzero.
2. The individual call flag octet: meaning of values other than 0x80, and of the 0x90 variant.
3. Whether the group and individual bitmaps can both mark one LSN, and how All Call or emergency calls appear in the
   System Status (no capture).
4. The maximum fragment count and whether middle fragments (position 0) occur; only only and first/last captured.
5. Rest Channel LSN bit 4 (LSN 16) in every PDU: inferred from field width, never captured.
6. Neighbor CSBK octet 3 bit 7, and why neighbor Rest Channel LSNs lag.
7. Short LC d1 bits 7-5 and d2 bits 2-0; whether the site field is 3 or 5 bits wide.
8. FLCO 0x04/0x07 octets 3-4 (group) and 3 (private), and octet 6 bits 7-5; why one site uses FLCO 0x00 headers and
   another 0x04. The embedded LC and terminator forms used during a call that started with an FLCO 0x04 header.
9. Service options bits 5 and 4 (disputed between decoders).
10. CSBK opcodes 0x3A and 0x3C, and the call alert layouts.
11. The beacon interval range and default; only about 2 s has been observed, on two systems.
12. Whether the repeater number in the LSN is the repeater's configured channel ID or its list position, and whether
    LSNs above 16 exist on systems with more than 8 voice repeaters.
13. What a traffic slot carries during the hang time (idle bursts or CSBKs) before the closing System Status.
14. Whether the System Status from a traffic channel repeater ever lists calls of other sites (LCP); assumed not.
