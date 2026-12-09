<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# MOTOTRBO Connect Plus (receive only)

A radio on a Motorola MOTOTRBO Connect Plus system finds the site's control channel, stays on it while it waits, and
follows the calls it wants to hear to the traffic channel the control channel grants them. It never transmits on the
system. Motorola publishes no air interface specification for Connect Plus. The facts here come from public
reverse-engineered descriptions (SDR decoders, their issue trackers and captures) and from Motorola's public
brochures and Connect Plus System Planner; the maintainers' provenance record lists the sources per section.

Everything below the PDU layer is standard ETSI TS 102 361-1 and -2: BS-sourced repeater bursts, the CACH, BPTC, CSBK
and short LC framing, the voice superframe. Only the PDUs with feature set ID 0x06 and the short LCs with SLCO 9 and
10 are proprietary. Connect Plus is a third protocol: none of the Tier III PDUs ([dmr-trunking.md](dmr-trunking.md))
or the Capacity Plus PDUs ([capacity-plus.md](capacity-plus.md)) appear on it. Its shape is close to Tier III (a
dedicated control channel, grants that name a channel number), so the receive engine follows the Tier III engine's
pattern; its PDUs and channel numbering are its own.

| Section | Topic |
|---|---|
| 1 | Overview: the system, channel numbers, what the codeplug must give |
| 2 | Telling Connect Plus from other systems on air |
| 3 | PDUs: carriers and checks, then each PDU |
| 4 | Procedures and timing |
| 5 | Multi-site and roaming |
| 6 | Registration and a receive-only radio |
| 7 | What makes a receive-only follower misbehave |
| 8 | Test vectors |
| 9 | Open questions |

Confidence marks used in the tables:

| Mark | Meaning |
|---|---|
| C | Confirmed: two or more independent sources agree (decoders, captures, Motorola documents) |
| S | Single source, or one decoder plus captures, no contradiction |
| U | Unknown or disputed; do not depend on it |

## 1. Overview

### 1.1 The system

A Connect Plus site is a set of MOTOTRBO repeaters on different frequencies, run by a site controller. One timeslot
of one repeater is the site's **control channel**: it carries signaling continuously and never carries a call. Idle
radios listen to it. A call is set up on the control channel, which grants it a traffic channel (one slot of one
repeater); the radios in the call move there, and come back to the control channel when it ends. Sites are linked
over IP into a network.

| Fact | Value | Mark |
|---|---|---|
| Repeaters per site | up to 15 (30 timeslots) | C (Motorola brochure, a Motorola trainer's description) |
| Control channel | one timeslot per site, dedicated | C (Motorola, decoders) |
| Talk paths per site | 29: every timeslot but the control channel, including the other slot of the control channel repeater | C (Motorola: "15 repeaters, 29 voice/data talk paths"; one decoder sees calls on the control repeater's carrier) |
| Control channel slot | timeslot 1 of the control channel repeater | S (System Planner, seen only as an excerpt) |
| Control channel repeaters per site | more than one may be configured; the radio searches all of them | S (System Planner excerpt) |
| Sites per network | up to 70 in the 2014 brochure (35 in 2013), at most 770 traffic slots in all | C (Motorola, two dates) |
| Radio and group IDs | 24 bits ("over 16 million") | C (Motorola; every decoder reads 24-bit addresses) |
| Frequencies on air | never broadcast; the radio is programmed with them (1.3) | C |
| Channel spacing, modulation | standard DMR: 12.5 kHz, 4FSK 4800 symbols/s | C |

### 1.2 Channel numbers

A grant names a **logical channel number (LCN)**, which is a repeater of the site, and a timeslot.

| Quantity | Rule | Mark |
|---|---|---|
| LCN | 4 bits, 1-15, one per repeater of the site | C (three decoders read 4 bits; Motorola's 15 repeaters) |
| LCN 0 | never seen; treat as invalid | U |
| Timeslot | a separate bit, 0 = slot 1, 1 = slot 2 | C |
| Scope | per site: the same LCN on two sites is two different repeaters | S (the frequency file is per site; decoders map one site at a time) |

The LCN and slot bits sit next to each other on air (3.3), so the 5-bit pair LCN x 2 + slot bit is also a valid way to
read them. One decoder reads that 5-bit value and maps it to the same repeater and slot as the others. The engine
reads the LCN and the slot bit as two fields.

Site tools and scanner databases list each repeater of a Connect Plus site with its LCN (a "site frequency table").
These are the same numbers the grants carry. The LCN is configured in the site controller, not derived from frequency
order; the radio cannot learn it from the air.

### 1.3 What the codeplug must give

Motorola radios hold the frequencies in a **Network Frequency File** made by the Connect Plus programming software (and
updated over the air, 3.8). It lists, per site, each repeater's frequencies and LCN, marks which repeaters are control
channel repeaters, and carries the Network ID. The radio searches only frequencies marked as control channels (S,
System Planner excerpt). This radio needs the same facts in its codeplug.

| Item | Per | Notes |
|---|---|---|
| Network ID | system | 12 bits (3.9). Checked against SLCO 9 and 10; 0 = accept any |
| Sites | system | site number (8 bits, 3.9), up to 70 |
| Repeaters | site | LCN (1-15), receive frequency (the repeater's transmit), color code; transmit frequency for display only |
| Control channel flag | repeater | at least one per site |
| Own radio ID | system | 24 bits; private calls to it are followed when enabled (4.3). Section 6 says why they rarely come |
| Talkgroups listened to | system | 24-bit IDs, each with a listen flag; follow every group call (monitor) on/off |
| Private calls | system | on/off; monitor shows private calls to any ID |
| Data calls | system | always ignored by a voice follower (4.3) |

The codeplug holds these as a MOTOTRBO trunked system of kind 2
([mototrbo-trunked-codeplug.md](mototrbo-trunked-codeplug.md)): the Network ID, each repeater's site, its LCN as the
repeater number and the control channel flag, with talkgroups from the channel's RX group list. The engine is
`core/dmr/trunk/cnp_ms.c` (PDUs in `cnp_pdu.c`), run by `radio/radio_capplus.c`; host tests `cnpPduTest` (8.1, 8.2)
and `cnpMsTest` (8.3).

No PDU carries a frequency. Confirmed three ways: every decoder asks its user for an LCN-to-frequency table, no
decoder finds a frequency field in any Connect Plus PDU, and Motorola keeps the frequencies in a programmed file.

## 2. Telling Connect Plus from other systems on air

| Heard | Means | Mark |
|---|---|---|
| Short LC, SLCO 10 (CRC good) | this carrier is a Connect Plus control channel repeater; gives Network ID and site (3.9) | C |
| Short LC, SLCO 9 (CRC good) | this carrier is a Connect Plus traffic repeater; same fields | C |
| CSBK with FID 0x06 (octet 1) and a good CRC | Connect Plus signaling (3.2) | C |
| CSBK with FID 0x10, opcode 0x3E or 0x3B; short LC SLCO 15 | Capacity Plus ([capacity-plus.md](capacity-plus.md) 2) | C |
| CSBK with FID 0x00 Aloha; short LC SLCO 2 or 3 | ETSI Tier III ([dmr-trunking.md](dmr-trunking.md)) | C |

Notes:

- SLCO 9 and 10 are not assigned in TS 102 361-2. One decoder once took an SLCO 10 word for another vendor's because it
  read the first data octet as a feature set ID; the SLCO alone decides, and the data starts with the Network ID.
- A short LC alone is not enough to confirm: its CRC is 8 bits and corrupt words pass now and then. Confirm a control
  channel with two good SLCO 10 words with the same Network ID and site in a row, or one SLCO 10 plus one good FID 0x06
  CSBK on the carrier (4.1).
- A Tier III hunt on a Connect Plus control channel sees good CSBKs with FID 0x06 and no Aloha, and reports the other
  FID ([dmr-trunking.md](dmr-trunking.md) 6.1). That report is the cue to offer Connect Plus.

## 3. PDUs

### 3.1 Carriers and checks

| PDU | Carried in | Integrity check | Mark |
|---|---|---|---|
| FID 0x06 CSBKs | CSBK burst (data type 3) | CRC-CCITT, standard CSBK mask 0xA5A5 | C (two captured grants pass, 8.1; two decoders check it) |
| SLCO 9, 10 | CACH short LC, 4 fragments | standard short LC CRC-8, no mask | C (one captured word passes, 8.2) |
| Voice LCs | voice LC header, embedded LC, terminator | standard (RS(12,9) with the header and terminator masks; 5-bit checksum) | S |

No Connect Plus PDU uses an MBC, a CSBK preamble or a fragmented sequence that a voice follower needs. Each FID 0x06
CSBK is complete in itself.

Octets below are numbered from 0 as the modem delivers them, after BPTC decoding: octet 0 holds the last block flag
(bit 7), the protect flag (bit 6) and the 6-bit opcode, octet 1 the FID, octets 2-9 the fields, octets 10-11 the CRC.
Bit 7 is the most significant and first on air. In every capture octet 0 bit 7 is 1 and bit 6 is 0, so octet 0 reads
0x80 + opcode. A CSBK with the protect flag set is not decoded (standard).

### 3.2 Opcodes

All with FID 0x06. A receive-only voice follower acts on 0x03 and uses 0x01; it counts the rest as known Connect Plus
PDUs and ignores them, rather than as noise or another system.

| Opcode | Octet 0 | Meaning | Follower | Mark |
|---|---|---|---|---|
| 0x01 | 0x81 | neighbor site list (3.6) | learn neighbors | C |
| 0x03 | 0x83 | voice channel grant, repeated while the call lasts (3.3) | follow | C |
| 0x06 | 0x86 | data channel grant (3.4) | ignore | C (layout), S (meaning) |
| 0x0A | 0x8A | over-the-air file transfer announcement (3.8) | ignore | S |
| 0x0C | 0x8C | channel release after a data call (3.5) | see 3.5 | C (layout), S (meaning) |
| 0x10 | 0x90 | unknown; a source and a target radio ID (3.7) | ignore | S |
| 0x11 | 0x91 | registration request (3.7) | ignore | S |
| 0x12 | 0x92 | registration response (3.7) | ignore | S |
| 0x18 | 0x98 | talkgroup affiliation (3.7) | ignore | S |
| 0x1C | 0x9C | enhanced data revert (GPS) window announcement (3.8) | ignore | S |
| 0x1D | 0x9D | enhanced data revert (GPS) window grant (3.8) | ignore | S |
| other | | unknown | count, ignore | U |

The registration request (0x11) is an inbound PDU sent by a radio. Decoders see it in the outbound stream (the
repeater repeats inbound CSBKs, or the decoder hears the radio directly); either way a follower ignores it.

### 3.3 Voice channel grant (opcode 0x03)

Sent on the control channel when a voice call starts, then repeated for as long as the call (including its hang time)
holds the channel. Decoders treat a repeat as a "grant update" and use it to join late or to keep a call alive. One
decoder also sees these CSBKs on traffic channels and warns against treating them as a control channel there.

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0 | 7-0 | 0x83 | C |
| 1 | 7-0 | FID 0x06 | C |
| 2-4 | | source radio ID, 24 bits, high octet first | C (three decoders) |
| 5-7 | | destination, 24 bits: talkgroup for a group call, radio ID for a private call | C (three decoders read the field; its two meanings S) |
| 8 | 7-4 | LCN of the traffic repeater, 1-15 | C |
| 8 | 3 | traffic timeslot: 0 = slot 1, 1 = slot 2 | C |
| 8 | 2-0 | 0 in captures; meaning unknown | U |
| 9 | 7-0 | call type: 0x02 group voice, 0x03 private voice | S (one decoder, checked on several systems; captures fit) |
| 10-11 | | CRC | C |

Notes:

- The call type octet is the only way to tell a group call from a private call before reaching the traffic channel.
  One decoder reports that encrypted calls use the same values (encryption is not flagged here). Other values: follow
  as group if the destination is a listened talkgroup or monitor is on, else ignore (U).
- The destination of a private call is the called radio.
- The emergency flag and the privacy flag are not in the grant; they are known only from the voice LC (3.10).

### 3.4 Data channel grant (opcode 0x06)

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0, 1 | | 0x86, 0x06 | C |
| 2-4 | | target, 24 bits (radio or group; read as a radio by one decoder, as an ID by another) | C (field), U (kind) |
| 5 | 7-4 | LCN | C |
| 5 | 3 | timeslot bit, as 3.3 | C |
| 5 | 2-0 | unknown | U |
| 6 | 7-0 | unknown; one decoder notes it tracks octet 5 of the channel release (3.5) | U |
| 7-9 | | unknown | U |

A voice follower never follows a data grant. It must still parse it: a data grant for the traffic slot the radio is
following means that slot now carries data, so the voice call there has ended (4.4).

### 3.5 Channel release (opcode 0x0C)

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0, 1 | | 0x8C, 0x06 | C |
| 2-4 | | target, 24 bits | C (two decoders) |
| 5 | 7-0 | unknown; tracks the data grant's octet 6 | U |
| 6-9 | | unknown | U |

Decoders treat it as "this slot is done; go back to the control channel" and see it on traffic channels. One decoder
author reports that Connect Plus does not seem to send it at the end of a voice call, only of data. So the follower
treats it as a release of the slot it arrived on when heard there, and never depends on it to end a voice call (4.4).

### 3.6 Neighbor site list (opcode 0x01)

Sent on the control channel. Lists the site numbers of the neighbor sites. It carries no frequency and no LCN.

| Octet | Bits | Field | Mark |
|---|---|---|---|
| 0, 1 | | 0x81, 0x06 | C |
| 2-6 | 5-0 | neighbor site numbers, one octet each, in order; 0 = no entry. Entries end at the first 0 | C (three decoders read octets 2-6) |
| 2-6 | 7-6 | unknown; 0 in the one capture | U (two decoders mask them off, one reads 8 bits) |
| 7 | | a sixth entry in one decoder's reading; 0 in the capture | U |
| 8-9 | | unknown; octet 9 was 0x08 in the capture | U |

The entry is 6 bits wide in two decoders, so site numbers up to 63. The short LC site field is 8 bits (3.9) and
Motorola allows 70 sites, so a site above 63 may not fit here; the engine takes the 6 low bits and treats a neighbor
number as a hint, never as authoritative.

### 3.7 Registration, affiliation and opcode 0x10

These carry a radio and a second address. A receive-only radio sends none of them and needs none of them; they are
listed so that they decode as known PDUs.

| Opcode | Octets 2-4 | Octets 5-7 | Octet 8 | Octet 9 | Mark |
|---|---|---|---|---|---|
| 0x10 | source radio | target radio | unknown (octets 8-9, 16 bits) | | S |
| 0x11 registration request | source radio | target (the system) | unknown | unknown | S |
| 0x12 registration response | source | target radio | unknown (likely the result) | unknown | S |
| 0x18 talkgroup affiliation | radio | talkgroup it is affiliated to | unknown | unknown | S |

The affiliation PDU shows that the system tracks which talkgroup each registered radio listens to (6).

### 3.8 Over-the-air files and data revert windows

| Opcode | Content | Mark |
|---|---|---|
| 0x0A | announces an over-the-air file transfer (Motorola: the Network Frequency File and option board firmware). Octet 2 a message type, octets 3-4 a version, and a channel (LCN and slot) where the data is sent, read from octet 7 bit 0 to octet 8 bit 4 by the one decoder that parses it | S (meaning), U (layout) |
| 0x1C | enhanced data revert window announcement: window number (octet 2 bits 7-1), superframe (octet 3 bits 7-4), a repeater number (octet 3 bits 3-0), a reserved-for radio ID from octet 4 (0 = none) | S |
| 0x1D | enhanced data revert window grant: radio ID octets 2-4, superframe octet 6 bits 7-4, window from octet 8 bits 1-0 into octet 9 | U (the decoder marks it doubtful) |

A receive-only radio cannot take part in a file transfer, so it never updates its frequencies over the air. When a
system's frequencies change, the codeplug must be updated.

### 3.9 Site identity short LCs (SLCO 9 and 10)

Sent in the CACH of every keyed repeater of a site: SLCO 10 on the control channel repeater (both slots' CACH, since
the CACH is per carrier), SLCO 9 on traffic repeaters. They are the only system identity on air.

The short LC is 28 bits: SLCO (4 bits), then three data octets d0 d1 d2, then the CRC-8.

| Part | Bits | Field | Mark |
|---|---|---|---|
| SLCO | 4 | 9 traffic repeater, 10 control channel repeater | C (three decoders) |
| d0, d1 | d0 7-0, d1 7-4 | Network ID, 12 bits | C (two decoders; a third reads only the low 8 bits, which agrees for IDs below 256) |
| d1, d2 | d1 3-0, d2 7-4 | site number, 8 bits | C (three decoders) |
| d2 | 3-0 | unknown, 0 in the capture | U |

The carrier of the control channel repeater sends SLCO 10 on both slots' CACH even when its other slot carries a call.
SLCO 10 therefore says "the control channel is on this carrier", not "this slot is the control channel"; the CSBKs
say which slot.

### 3.10 Voice link control on traffic channels

Calls on traffic channels are ordinary DMR voice calls: voice LC header, superframes with embedded LC, terminator
with LC. No decoder has a Connect Plus specific voice LC, and none reports one with FID 0x06. The follower takes:

| FLCO | FID | Meaning | Mark |
|---|---|---|---|
| 0x00 | 0x00 or 0x10 | group voice, standard layout: service options octet 2, talkgroup octets 3-5, source octets 6-8 (24 bits each) | S |
| 0x03 | 0x00 or 0x10 | private voice, standard layout | S |

Service options (octet 2) bit 7 is emergency and bit 6 privacy, as in the standard. The voice LC confirms the call the
grant announced: the destination must match the grant's. Restricted access (RAS) systems fold a key into the LC
checks; a voice LC that fails them is not used to decide anything, but the voice is still played (4.4).

## 4. Procedures and timing

The receive engine follows the Tier III engine's pattern ([dmr-trunking.md](dmr-trunking.md) 6): the radio core feeds
it CSBKs, short LCs, voice LCs and sync activity per slot, and polls it for "tune to repeater LCN n of site s, listen
to slot t (or both)". It never transmits, so there is no access side.

### 4.1 Finding the control channel (hunt)

The candidates are the selected site's control channel repeaters, in codeplug order, then (multi-site, 5) the
neighbor sites' control channel repeaters, then every other programmed site's. After a loss, the lost control channel
is tried first.

| Heard on a candidate | Result |
|---|---|
| Two SLCO 10 in a row with the programmed Network ID (or any, when it is 0) and the same site, or one SLCO 10 plus a good FID 0x06 CSBK | confirmed: camp. The slot that carries the FID 0x06 CSBKs is the control channel; until one is seen, listen to both |
| SLCO 10 or 9 with another Network ID, twice | another system: next candidate at once. Keep what was heard for the user, as the Tier III hunt does |
| SLCO 9 (a traffic repeater) | not a control channel: next candidate. Note the site it names |
| Nothing (no sync) for the dwell | next candidate |
| A color code other than the repeater's programmed one | ignored throughout |

A whole pass with nothing confirmed is "no system" for the user; the hunt goes on.

### 4.2 On the control channel (camped)

| Heard | Action |
|---|---|
| Voice grant (3.3) for a call of interest (4.3) | follow it: tune to the LCN's repeater, listen to the granted slot |
| Voice grant not of interest | note it (the user can see the site's activity); stay |
| Voice grant naming the control channel's own carrier and the other slot | follow it the same way; only the slot changes |
| Neighbor list (3.6) | update the site's neighbors |
| Data grant, release, registration, affiliation, other FID 0x06 | count, stay |
| Any good FID 0x06 CSBK or SLCO 10 with our Network ID and site | restart the loss timer |
| Nothing good for the loss time | hunt (4.1) |
| SLCO 10 with another site or network | the carrier changed hands: hunt |

A grant naming an LCN with no programmed repeater on this site is not followed. The engine counts it and keeps the
last such LCN, so the user can see which repeater is missing from the codeplug.

### 4.3 Deciding to follow a call

| Call | Followed when |
|---|---|
| Group (call type 0x02) | the talkgroup is listened to, or monitor is on |
| Private (call type 0x03) | private calls are on and the destination is the radio's own ID, or monitor is on |
| Data grant | never |
| Call type other than 2 or 3 | as group, when the destination is a listened talkgroup or monitor is on (U) |

When several qualify at once, follow the first in the receive list's order. While following a call, the radio leaves
it only for a grant to a talkgroup of higher priority in the list (emergency is not visible in the grant, 3.3). Grants
are heard only on the control channel, so a radio on a traffic channel learns of another call only when it returns.

### 4.4 On the traffic channel (following)

The radio listens to one slot of the granted repeater.

| Heard on the followed slot | Result |
|---|---|
| Voice LC header, embedded LC or voice sync of the call | the call stays alive; show the source |
| A voice LC with another destination | another call took the slot: return to the control channel |
| Terminator | the over ended; stay for the traffic hang time below |
| Data header, data blocks, or a channel release (3.5) | the slot carries data or was released: return |
| SLCO 9 or 10 with another Network ID or site in the CACH | wrong repeater: return and count it |
| No voice for the traffic hang time after the last voice or terminator | return to the control channel |
| No sync of any kind on the slot for the traffic loss time | return |

Bursts on the other slot are another call; ignore them.

**Return and re-grant.** The control channel keeps repeating a call's grant through its hang time, and decoders report
that it may still list the grant after both slots of the traffic repeater have gone idle. A radio that returns as soon
as the over ends would be sent straight back. So after returning from a call the radio does not follow a grant for the
same LCN, slot and destination again within the re-grant hold time, unless the grant names a different source (a new
talker in the same conversation). A grant for that call on a different LCN or slot is a new call and is followed at
once.

### 4.5 Timers and constants

| Name | Value | Basis |
|---|---|---|
| Hunt dwell on a candidate | 500 ms | design value: a control channel sends a CSBK every 60 ms on its slot and a complete short LC every 120 ms |
| Short LC confirmation | 2 words with the same content | design value, as the Tier III hunt |
| Control channel loss time | 2 s with nothing good | design value: the control channel is continuous, so a short gap is a loss. Same order as the decoders' 2 s rules |
| Traffic hang time | 3 s after the last voice or terminator | design value; the system's own hang time is configured and not on air. One decoder waits 2 s, one releases a talkgroup 2 s after its last grant |
| Traffic loss time | 1 s with no sync of any kind | design value |
| Re-grant hold time | 4 s | design value: longer than the hang time, so a grant that outlives its call is not followed again |
| Neighbor list lifetime | 60 s without a repeat | design value |

The "design value" rows are this spec's choices, not observed facts; host tests use them through named constants.

### 4.6 Loss and recovery

| Situation | Action |
|---|---|
| Control channel silent for the loss time | hunt (4.1), lost control channel first; then the site's other control channel repeaters (1.1) |
| Grant to an LCN with no programmed repeater | count, show the LCN, stay |
| Grant repeated for a call the radio just left | the re-grant rule (4.4) |
| Traffic repeater dekeys during a call | return after the traffic loss time |

## 5. Multi-site and roaming

A radio is on one site at a time and follows section 4 there.

| Topic | Fact | Mark |
|---|---|---|
| Site identity | SLCO 9 and 10 carry the Network ID and site number on every keyed carrier (3.9) | C |
| Neighbors | the control channel's neighbor list gives site numbers only (3.6); the codeplug maps them to control channel frequencies | C (list), S (no frequencies) |
| Motorola radio's roaming | by signal strength between control channels, with two thresholds (preferred and minimum, the minimum down to -120 dBm) and a wait time; the radio registers at each new site | S (System Planner excerpt) |
| Wide area calls | a talkgroup call is carried at every site where a member radio is registered (6) | S |

The radio changes site with the existing roaming engine's rules ([dmr-roaming.md](dmr-roaming.md)), using the
neighbor list:

- Candidate sites are the current site's neighbors, learned from the neighbor list, else from the codeplug; then every
  other programmed site.
- A candidate is accepted when its control channel is confirmed (4.1) with the expected site number.
- While receiving a call of interest the radio does not change site.
- The radio cannot register, so changing site never changes what the system sends where (6).

## 6. Registration and a receive-only radio

| Fact | Mark |
|---|---|
| A Motorola radio registers with a site on its control channel (registration CSBKs, not IP data), and again when it loses a site and finds another | S (System Planner excerpt; the PDUs are seen on air, 3.7) |
| On registration the controller affiliates the radio with its registration talkgroup (the selected channel's talkgroup) | S (System Planner excerpt; affiliation PDU on air, 3.7) |
| The site controllers track each radio by its registrations; a group call is carried only at the sites where radios are registered for it | S (a Motorola trainer's description) |
| Radio IDs and the Connect Plus ESN are validated by the system | C (Motorola brochure and trainer) |
| Whether a talkgroup can be set to be carried at a site with no registered member | U (Capacity Max has static site association; nothing seen for Connect Plus) |

Consequences for a radio that never transmits:

- It hears a group call at its site only when some other radio registered there is affiliated with that talkgroup
  (or the call was set up there for another reason). A talkgroup with no registered member at the site is simply not
  granted there. The radio cannot change that.
- Grants are broadcast to the whole site and name the channel, so the radio follows any call that is granted at its
  site, registered or not. Nothing in a grant is addressed to a registered radio only.
- Private calls to the radio's own ID essentially never come: the system has no registration for it, so it has no site
  to send them to, and its ID may not even be valid on the system. The private call option is kept for monitoring
  other radios' calls.
- It can never update its frequency file over the air (3.8).

The user documentation should say this in plain terms: the radio hears the talkgroups that radios registered at the
same site are using.

## 7. What makes a receive-only follower misbehave

| Trap | Avoid it by |
|---|---|
| Following a repeated grant back to a call that just ended (4.4) | the re-grant hold |
| Taking the control channel repeater's other slot, or a traffic carrier, for the control channel | camping only where FID 0x06 CSBKs arrive on the slot, not on SLCO 10 alone (3.9); SLCO 9 means a traffic repeater |
| Treating a grant CSBK heard on a traffic channel as a control channel | acting on grants only while camped |
| Waiting for a channel release that never comes for voice (3.5) | ending a call on silence and hang time |
| Reading LCN and slot as one 5-bit LSN, as Capacity Plus does | 3.3 and 1.2: the LCN is the repeater, the slot a separate bit |
| A grant whose LCN has no programmed repeater | not followed, shown to the user (4.2) |
| A short LC word that passed its 8-bit CRC by chance | two-word confirmation (4.1) |
| Following data grants, or staying on a slot that turned to data | data grants are never followed; data on the followed slot ends the call (4.4) |
| Restricted access systems | their voice LCs fail the standard checks; follow on the grant and voice sync, and use the LC only when it passes |
| Two Connect Plus systems sharing frequencies | the Network ID check on SLCO 9/10 (4.1) |
| Expecting calls for talkgroups no one at the site uses | section 6; the user docs say so |

## 8. Test vectors

All hex is octets as the modem delivers them. CSBKs include their CRC (octets 10-11). "Captured" vectors come from
real systems; "constructed" ones were made for this spec from the layouts above. Every CSBK marked CRC good passes the
standard check (CRC-CCITT, then the mask 0xA5A5) and every short LC the standard CRC-8, verified for this spec.

### 8.1 CSBKs

| Id | Octets | Source | Decoded |
|---|---|---|---|
| V1 | 83 06 02 4D E7 01 D0 77 10 03 C2 CA | captured, CRC good | voice grant: source 151015, destination 118903, LCN 1, slot 1, call type 0x03 (private) |
| V2 | 83 06 01 B9 DA 00 04 C0 28 02 AA FF | captured, CRC good | voice grant: source 113114, talkgroup 1216, LCN 2, slot 2, call type 0x02 (group) |
| V3 | 81 06 01 07 2B 39 1F 00 00 08 C9 4D | constructed from a decoded capture (the real CRC was not published; this one is computed) | neighbor list: sites 1, 7, 43, 57, 31 |
| V4 | 83 06 00 00 64 00 00 0A 30 02 EE 86 | constructed, CRC good | voice grant: source 100, talkgroup 10, LCN 3, slot 1, group |
| V5 | 83 06 00 00 65 00 00 03 F8 03 BA 6B | constructed, CRC good | voice grant: source 101, destination radio 3, LCN 15, slot 2, private |
| V6 | 86 06 00 00 65 18 00 00 00 00 8D 37 | constructed, CRC good | data grant: target 101, LCN 1, slot 2 |
| V7 | 8C 06 00 00 65 00 00 00 00 00 1F 81 | constructed, CRC good | channel release: target 101 |
| V8 | 83 06 02 4D E7 01 D0 77 10 03 C2 CB | V1 with the last CRC octet changed | CRC fails: dropped and counted |

V1 and V2 were captured on two different systems.

### 8.2 Short LCs

Written as SLCO, the three data octets, then the CRC-8 octet.

| Id | SLCO | d0 d1 d2 | CRC-8 | Source | Decoded |
|---|---|---|---|---|---|
| V9 | A | 08 D0 90 | 8E | captured, CRC good | control channel repeater, Network ID 141 (0x08D), site 9 |
| V10 | 9 | 08 D0 90 | B4 | constructed, CRC good | traffic repeater, Network ID 141, site 9 |
| V11 | A | 08 D0 91 | 8E | V9 with d2 changed | CRC fails: dropped |

V3 and V9 come from one system at one time: its own site 9 and its neighbors 1, 7, 43, 57 and 31.

### 8.3 Sequences for engine tests

Codeplug for these: Network ID 141, site 9 with LCN 1 (control channel repeater), 2, 3 and 15 programmed; talkgroups
10 and 1216 listened to; own ID 3.

| Test | Feed | Expect |
|---|---|---|
| Camp | V9, V9 on LCN 1 | camped on LCN 1; slot not yet known |
| Camp on CSBK | V9, then V3 on slot 1 | camped, control channel LCN 1 slot 1; neighbors 1, 7, 43, 57, 31 learned |
| Wrong network | SLCO 10 with Network ID 142, twice | next candidate; other network 142 reported |
| Traffic repeater | V10, V10 on a candidate | not camped; next candidate |
| Follow group | camped, V2 | tune LCN 2, slot 2 |
| Not of interest | camped, talkgroup 1216 not listened to, V2 | stay |
| Same carrier | camped on LCN 1 slot 1, a grant for LCN 1 slot 2 to talkgroup 10 | listen to LCN 1 slot 2 |
| Private | private calls on, V5 | tune LCN 15, slot 2. With private calls off, or V1 (destination 118903, not ours, monitor off): stay |
| Unmapped | LCN 3 removed from the codeplug, camped, V4 | not followed; unmapped LCN 3 counted and shown |
| Data | camped, V6 | stay; counted |
| Data on the followed slot | following LCN 1 slot 2, then a data header on that slot | return to the control channel |
| Release | following LCN 1 slot 2, V7 heard on that slot | return |
| Hang time | following V4's call, a terminator, then silence | return after the traffic hang time |
| Re-grant | just returned from V4's call, V4 again within the hold time | stay. V4 with source 102: follow. V4 after the hold time: follow |
| Bad CRC | V8 | dropped, counted, no action |
| Loss | camped, nothing for the loss time | hunt, LCN 1 first |

## 9. Open questions

1. Octet 9 of the voice grant: values other than 0x02 and 0x03 (broadcast, all-call, emergency?) and octet 8 bits 2-0.
2. Whether a voice grant can name an individual call whose destination is a talkgroup-sized ID (the destination field
   meaning is inferred only from the call type octet).
3. How often the control channel repeats a grant, and exactly when it stops after the call's hang time.
4. Whether Connect Plus ever sends the channel release (0x0C) for voice; its octets 5-9.
5. The data grant's octets 6-9 and its target kind.
6. The neighbor list's entry width (6 or 8 bits), octet 7 and octets 8-9 (0x08 seen); how sites above 63 appear.
7. Short LC d2 bits 3-0.
8. Whether the control channel is always on timeslot 1, and what the other slot of a control channel repeater carries
   when idle.
9. Whether a talkgroup can be carried at a site with no registered member (static association, all-call, emergency).
10. The voice LC FID used on traffic channels (0x00 or 0x10) on real systems; no capture was found.
11. Layouts of opcodes 0x0A, 0x10, 0x11, 0x12, 0x18, 0x1C and 0x1D beyond the addresses.
12. Whether a radio's ID that the system never registered can still be the destination of a private call grant.
