<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# MOTOTRBO Capacity Max (receive only)

A radio on a Motorola MOTOTRBO Capacity Max system finds the site's control channel, stays on it, and follows the
calls it wants to hear to the payload channel and slot they are granted. It never transmits on the system. Motorola
publishes no air interface specification. The facts here come from public reverse-engineered descriptions (SDR
decoders, their issue trackers, test data and logs, and one public capture) and from Motorola's public product
material; the maintainers' provenance record lists the sources per section.

Capacity Max is an ETSI TS 102 361-4 (Tier III) trunked system with Motorola additions. Its control channel is a TSCC
that sends the standard PDUs with the standard feature set ID (FID 0): C_ALOHA, C_BCAST, the channel grants, P_CLEAR.
The additions use the Motorola FID 0x10. This spec is therefore written as a delta to the Tier III follower
([dmr-trunking.md](dmr-trunking.md)): section 3 lists, PDU by PDU, what is standard, what is the standard layout under
FID 0x10, and what is Motorola's own, and sections 4 to 7 give the layouts and behavior the Tier III spec doesn't
already have. Section and table numbers of the standard are TS 102 361-4's unless marked -1 or -2.

| Section | Topic |
|---|---|
| 1 | Overview: the system, its modes, what the codeplug must give |
| 2 | Telling Capacity Max from other systems on air |
| 3 | Differences from ETSI Tier III, PDU by PDU |
| 4 | PDUs: checks, then each PDU the follower needs |
| 5 | Channel numbers and frequencies |
| 6 | Procedures and timing |
| 7 | Restricted access (RAS) |
| 8 | Data and what to ignore |
| 9 | Mapping onto the Tier III engine |
| 10 | Test vectors |
| 11 | Open questions |

Confidence marks used in the tables:

| Mark | Meaning |
|---|---|
| C | Confirmed: two or more independent sources agree (decoders, captures, Motorola material) |
| S | Single source, or one decoder plus captures, no contradiction |
| U | Unknown or disputed; do not depend on it |

## 1. Overview

### 1.1 The system

A Capacity Max site is a set of MOTOTRBO repeaters linked by IP to a system server. One repeater slot is the site's
dedicated control channel; the other slots are payload channels granted per call. Sites are linked, and a talkgroup
call is carried at every site where a member is registered.

| Fact | Value | Mark |
|---|---|---|
| Control channel | one per site, always on slot 1 of its repeater | S (Motorola, via planner summary) |
| Candidate control channels | up to 4 repeaters per site; the system picks the preferred one with the lowest repeater ID, and moves the control channel only when that repeater fails or a preferred one recovers. It never rotates it on a schedule | S (Motorola) |
| Slot 2 of the control channel repeater | carries the FID 0x10 Aloha (4.2) while idle; granted as a payload channel only when no other slot at the site is idle | C (Aloha: Motorola, captures of two systems, a forum report); S (grant: Motorola) |
| Composite control channel (TSCC slot lent to a call, -4 5.3.2) | not supported | S (Motorola) |
| Voice and data repeaters per site | up to 15, plus up to 6 data-only repeaters | S (Motorola datasheet) |
| Sites per system | 250 or 750, depending on the document and release | S (Motorola) |
| Radio and talkgroup IDs | 24 bits on air; IDs above 65535 are in use (10041001, 5790916 captured) | C |
| System identity | C_SYScode, as in Tier III (dmr-trunking.md section 4). NET and SITE are used as sent: Motorola's tools number them without the +1 some decoders add, and Capacity Max uses no location area (DMRLA) | C |
| Frequencies on air | never seen: grants name logical channel numbers only (section 5) | S |
| Color code | per repeater, as in Tier III | S |
| Restricted access (RAS) | common; when on, nearly every CSBK and full LC fails the standard check (section 7) | C |

### 1.2 Modes

Motorola names three modes. Only the first two are system modes; the follower must handle both.

| Mode | On air | Mark |
|---|---|---|
| Open System Mode | standard Tier III signaling, so third-party Tier III radios work. MOTOTRBO radios also register on slot 2 of the control channel repeater and arbitrate the floor on the payload channel during hang time | S (Motorola) |
| Advantage Mode | as Open System Mode, plus a proprietary call announcement CSBK (FID 0x10, opcode 0x22) on the control channel that announces ongoing talkgroup calls compactly, for faster late entry; talkgroups below 1024 only. Non-MOTOTRBO radios are not supported | C (Motorola, two decoders, captures) |
| Open Radio Mode | a MOTOTRBO radio on another vendor's Tier III system; not a Capacity Max site | S (Motorola) |

Open System Mode is said to send its own call announcement, FID 0x10 opcode 0x21, with 24-bit talkgroups (4.5). No
capture shows it. A forum report says the two modes can be told apart only by calls to talkgroups 1 to 0x3FC, which
Advantage Mode announces with opcode 0x22.

### 1.3 What the codeplug must give

| Item | Per | Notes |
|---|---|---|
| System kind | system | Capacity Max (a Tier III system with the extensions of this spec, section 9) |
| Model and network | system | as for Tier III (dmr-trunking.md 12.1); checked against every Aloha |
| Sites | system, optional | the site numbers the radio may camp on; empty means any |
| Control channel candidates | site | up to 4 frequencies per site, each with its color code; hunted in order |
| Channel table | system | logical channel number (LPCN, 1-4094) to receive frequency, for every repeater the system may grant (section 5). Required: the system sends no frequencies |
| Talkgroups listened to | system | 24-bit IDs, each with a listen flag; all-call and monitor as for Tier III |
| Own radio ID | system | 24 bits; private calls to it are heard |
| Beacon interval | system, optional | 1-10 s, for a site whose control channel sleeps between beacons (6.5); 0 or absent: the control channel transmits continuously |
| Accept invalid CRC | system or channel | needed on a RAS system (section 7); the existing channel option |

## 2. Telling Capacity Max from other systems on air

| Heard (CRC good, or accepted by the RAS rule of section 7) | Means | Mark |
|---|---|---|
| CSBK opcode 0x19 (octet 0 = 0x99) with FID 0x10 | Capacity Max Aloha (4.2) | C |
| CSBK opcode 0x22 or 0x21 with FID 0x10 (octet 0 = 0xA2, 0xA1) | Capacity Max call announcement (4.5) | C (0x22), S (0x21) |
| C_ALOHA with FID 0 on slot 1 and an FID 0x10 Aloha with the same C_SYScode on slot 2 of the same carrier | a Capacity Max control channel | C |
| C_ALOHA with FID 0 only | any Tier III system, Capacity Max included (an FID 0x10 Aloha may follow on slot 2) | C |
| FID 0x10 CSBK opcode 0x3E or 0x3B | Capacity Plus, not Capacity Max ([capacity-plus.md](capacity-plus.md)) | C |
| FID 0x06 CSBKs | Connect Plus | C |
| Short LC C_SYS_Parms or P_SYS_Parms (SLCO 2, 3) | Tier III, Capacity Max included; never Capacity Plus | C |
| Short LC SLCO 15 | Capacity Plus rest channel, or a Capacity Max activity update (4.7). On a carrier that also sends SLCO 2 or 3 it is always Capacity Max | C |
| BPTC reserved bit R(2) set on CSBKs that fail the standard CRC | RAS (section 7): a Motorola system, Capacity Max included | C |

Notes:

- An FID 0x10 Aloha has the C_ALOHA layout, so a Tier III engine that reads the FID would take it for an Aloha. Its
  PAR field is always 1 (category A only) on the three systems captured, while the same site's FID 0 Aloha says 3.
  Its PAR must not be used to refuse a radio of category B (9).
- The opcodes 0x19, 0x21 and 0x22 mean C_ALOHA, C_ACKU and P_ACKD under FID 0. The FID decides. One decoder notes
  that opcodes 0x20-0x23 occur on Capacity Max with FID 0x10 and do not mean the acknowledgements there.
- A Capacity Max site with RAS fails the standard CRC on every CSBK, so a strict hunt hears nothing it can check on
  the control channel: no Aloha, no foreign FID. Only the short LCs pass (they are not keyed). See 6.1 and section 7.

## 3. Differences from ETSI Tier III, PDU by PDU

"Standard" means the PDU, its FID 0 and its layout are exactly TS 102 361-4's; the Tier III engine already decodes
it. "Standard layout, FID 0x10" means the standard opcode and bit layout sent with FID 0x10. "Motorola" means a PDU of
Motorola's own, laid out in section 4.

| Function | PDU on Capacity Max | Kind | Where | Mark |
|---|---|---|---|---|
| Control channel identification and system identity | C_ALOHA, FID 0, slot 1 of the control channel | Standard | dmr-trunking.md 3, 4; here 4.2 | C |
| Second Aloha, for MOTOTRBO registration on slot 2 | opcode 0x19, FID 0x10, slot 2 of the control channel repeater | Standard layout, FID 0x10; PAR differs | 4.2 | C |
| System identity on the CACH | C_SYS_Parms (control channel), P_SYS_Parms (payload channels), CSC always 0 | Standard | 4.7 | C (CSC: S) |
| Adjacent sites | C_BCAST Adjacent_Site (type 6) | Standard | 4.3 | C |
| Channel/frequency announcement | C_BCAST Chan_Freq, CG_AP appended blocks: never observed | (absent) | section 5 | S |
| Voice grants | TV_GRANT, PV_GRANT, BTV_GRANT, FID 0, logical channel numbers | Standard | 4.4 | C |
| Data grants | PD_GRANT, TD_GRANT, FID 0 | Standard | 4.4 | C |
| Late entry to ongoing talkgroup calls | call announcement, opcode 0x22 (Advantage Mode) or 0x21 (Open System Mode), FID 0x10 | Motorola | 4.5 | C (0x22), S (0x21) |
| Late-entry grants (Late_Entry = 1) | none observed; every captured grant has Late_Entry 0 | (absent?) | 4.4 | S |
| Call end, return | P_CLEAR, FID 0, on the payload slot | Standard | 4.6 | C |
| Activity on a payload carrier | short LC SLCO 14 and 15 | Motorola | 4.7 | S |
| Voice header and terminator | full LC FLCO 0 (group) or 3 (unit to unit) with FID 0 or 0x10, standard layout | Standard, or standard layout FID 0x10 | 4.8 | C |
| Embedded LC | standard; on RAS systems FLCO with bit 0x10 or 0x20 added, FID 0x10 | Standard layout, FID 0x10 | 4.8 | C |
| Talker alias | FLCO 4-7 (FID 0) or 0x14-0x17 (FID 0x10), standard layout | Standard layout | 4.8 | S |
| CRC and checksums | standard masks; RAS replaces the CRC of CSBKs, data and full LCs with a keyed check | Standard, except RAS | 4.1, 7 | C |
| MBC | none observed | (absent) | 4.1 | S |
| Composite TSCC | not used; slot 2 of the control channel repeater is a normal payload channel | (absent) | 6.3 | S |
| Power save, CSC | CSC always 0 in C_SYS_Parms | Standard field, unused | 4.7 | S |

What the Tier III engine already does right on a Capacity Max site without RAS: hunt, confirm on the FID 0 C_ALOHA,
camp, follow new-call grants, return on P_CLEAR, learn adjacent sites. What it lacks: late entry from the channel
update (opcode 0x22/0x21), the FID 0x10 Aloha (counted as a foreign FID today, harmless once camped), RAS, and the
timing of a sleeping control channel. Section 9 lists the changes.

## 4. PDUs

Octets are numbered from 0 as the modem delivers them; bit 7 is the most significant and first on air. "PDU bit n"
counts from bit 7 of octet 0 (n = 0) to bit 0 of octet 11 (n = 95), as TS 102 361-4's figures do.

### 4.1 Carriers and checks

| PDU | Carried in | Check without RAS | With RAS |
|---|---|---|---|
| All CSBKs (FID 0 and 0x10) | CSBK burst, data type 3 | CRC-CCITT, mask 0xA5A5 (-1 B.3.12) | keyed; fails the standard check |
| Data header, PI header | data bursts | standard masks | keyed; fails |
| Voice LC header, terminator | full LC bursts | RS(12,9), masks 0x969696 and 0x999999 | keyed; fails |
| Embedded LC | voice bursts B-E | 5-bit checksum | keyed; fails |
| Short LC (SLCO 2, 3, 14, 15) | CACH, 4 fragments | CRC-8, no mask | not keyed; passes |
| Data blocks, packet CRC-32, RC, SB | | standard | not keyed; passes |

Without RAS, Capacity Max PDUs pass the standard checks: decoders read non-RAS sites without any CRC override (C).
No captured CSBK of a non-RAS Capacity Max site is available; the vectors in section 10 are RAS captures (their
standard CRC is given next to the captured one) and constructed PDUs. Every short LC in section 10 passes the
standard CRC-8.

No Capacity Max PDU in any capture uses an MBC or an appended block.

### 4.2 Alohas (opcode 0x19, FID 0 and FID 0x10)

Both use the C_ALOHA layout of TS 102 361-4 7.1.1.1.1 (dmr-trunking.md 3): bits 16-23 reserved, TSCCAS, site
timeslot sync, version (3 bits), offset, active connection; bits 24-39 Mask (5), service function (2), NRand_Wait (4),
Reg, Backoff (4); bits 40-55 C_SYScode; bits 56-79 MS address.

| | FID 0 C_ALOHA | FID 0x10 Aloha | Mark |
|---|---|---|---|
| Slot | 1 of the control channel (the TSCC) | 2 of the control channel repeater | C |
| Rate while idle | every second CSBK on slot 1, alternating with C_BCAST (6.2) | every CSBK on slot 2 | S (one capture; a second log agrees for slot 2) |
| Fields seen | version 2, active connection 1, Mask 0, service function 0, NRand_Wait 7, Reg 1, Backoff 6, MS address 0 | the same | C |
| C_SYScode MODEL, NET, SITE | the site's | the same as the FID 0 Aloha of that site | C |
| PAR | 3 (A and B) | 1 (A only) on all three systems seen | C (value), U (meaning) |
| Reserved bit 16 | 0 | 0 | C |

An FID 0x10 Aloha with a nonzero MS address is addressed to one radio, as in the standard (S). Slot 2 is where
MOTOTRBO radios register in Open System Mode; that the same Aloha appears on Advantage Mode sites is shown by captures
of both.

### 4.3 C_BCAST (opcode 0x28, FID 0)

Standard. Only announcement type 6 (Adjacent_Site) is captured. The adjacent TSCC is named by its LPCN in the low 12
bits of parameters 2, never by absolute frequencies. The control channel cycles through its neighbors one per
C_BCAST, interleaved with its C_ALOHAs (6.2). LPCNs of neighbors and of the home site's payload channels are distinct
across the system (one capture: neighbors on 1, 5, 12, 14; calls on 9, 10, 15), so LPCNs are system-wide numbers.

| Captured | Site | Neighbor named |
|---|---|---|
| system A (Small, net 1, site 3) | 3 | sites 1, 2, 4, 5 on LPCN 1, 5, 12, 14 |
| system F (Large, net 1, site 1) | 1 | sites 2, 3, 4, 5, 10, 12 on LPCN 73, 96, 38, 37, 81, 64 |

Vote_Now, Chan_Freq and other broadcast types are not seen (U whether they are ever sent).

### 4.4 Grants (opcodes 0x30-0x38, FID 0)

Standard layout and FID 0, on slot 1 of the control channel: bits 16-27 LPCN, bit 28 slot (0 = slot 1), bit 29
Late_Entry (voice) or hi-rate (data), bit 30 emergency, bit 31 offset or call direction, bits 32-55 target, bits
56-79 source.

| Observation | Mark |
|---|---|
| A grant is repeated 2 to 6 times on the control channel at call set-up | C |
| The same grant is also sent on the granted payload slot, 2 to 3 times, before the voice header | C (two systems) |
| LPCN is always logical (1-4094); 0xFFF (CG_AP) never seen | S |
| Late_Entry is 0 in every captured grant; ongoing calls are announced by call announcements instead (4.5) | S |
| A grant may name slot 2 of the control channel's own repeater (when all other slots are busy) | S (Motorola) |
| Source and target are 24-bit IDs; gateway addresses (TSI 0xFFFECA) as in the standard | C |

### 4.5 Call announcements (opcodes 0x22 and 0x21, FID 0x10)

Motorola. Sent on slot 1 of the control channel, interleaved with the Aloha and grants, repeatedly while a call
lasts. Each names one or two payload channels (LPCN, same numbering as the grants) and the talkgroup on each of
their slots. A talkgroup field of 0 means the slot carries no talkgroup call. The follower treats each nonzero entry
as a late-entry talkgroup voice grant: no source, not an emergency, not broadcast.

**Opcode 0x22 (Advantage Mode): two channels, 10-bit talkgroups.**

| PDU bits | Octets.bits | Field | Mark |
|---|---|---|---|
| 0 | 0.7 | Last block, 1 | C |
| 1 | 0.6 | Protect flag, 0 | C |
| 2-7 | 0.5-0.0 | Opcode 0x22 | C |
| 8-15 | 1 | FID 0x10 | C |
| 16-27 | 2.7-3.4 | Channel A LPCN | C |
| 28-37 | 3.3-4.6 | Channel A slot 1 talkgroup | C |
| 38-47 | 4.5-5.0 | Channel A slot 2 talkgroup | C |
| 48-59 | 6.7-7.4 | Channel B LPCN; 0 means no channel B | S (zero in every capture) |
| 60-69 | 7.3-8.6 | Channel B slot 1 talkgroup | S |
| 70-79 | 8.5-9.0 | Channel B slot 2 talkgroup | S |
| 80-95 | 10-11 | CRC-CCITT, mask 0xA5A5 (keyed with RAS) | C |

Checked on a capture: the announcement named LPCN 9 slot 2 talkgroup 125 while the grant for that call named LPCN 9 slot 2
talkgroup 125, and LPCN 9 slot 1 talkgroup 125 for the next call granted on LPCN 9 slot 1. A third call, on LPCN 10
slot 2, was heard only through announcements: its grant is not in the capture.

Talkgroups that don't fit 10 bits are not announced by opcode 0x22. Motorola says faster late entry applies below
1024; a forum report says 1 to 0x3FC (1020). How a larger talkgroup's ongoing call is announced in Advantage Mode is
unknown (11).

**Opcode 0x21 (Open System Mode): one channel, 24-bit talkgroups.**

| PDU bits | Octets.bits | Field | Mark |
|---|---|---|---|
| 0-15 | 0-1 | as 0x22, opcode 0x21 | S |
| 16-27 | 2.7-3.4 | LPCN | S |
| 28-31 | 3.3-3.0 | unknown; take as reserved | U |
| 32-55 | 4-6 | Slot 1 talkgroup | S |
| 56-79 | 7-9 | Slot 2 talkgroup | S |
| 80-95 | 10-11 | CRC | S |

Two decoders read this layout; neither has a capture to show. Implement it, but test it only with constructed
vectors and count what it decodes.

### 4.6 P_CLEAR and other standard CSBKs

P_CLEAR (opcode 0x2E, FID 0) is standard. Captured at the end of every call, three times on the payload slot after
the terminator: LPCN 0 (return to the control channel), group flag 1, target the talkgroup, source TSI (0xFFFECA). A
P_CLEAR to ALLMSI (0xFFFED4) from TSI, group flag 0, LPCN 0, also appears on payload slots. Both mean return, as in
the standard (C).

Also seen with FID 0, standard: C_AHOY, C_ACKD, data headers. Opcodes 0x20 and 0x23 with FID 0x10 are reported
beside 0x21 and 0x22 and are not the acknowledgements either (one decoder); their layout is unknown and the follower
ignores them.

### 4.7 Short LCs

Written as SLCO, d0, d1, d2 (the 24 data bits, d0 first), then the CRC-8 octet. All pass the standard CRC-8, RAS or
not.

| SLCO | Name | Where | Kind | Mark |
|---|---|---|---|---|
| 2 | C_SYS_Parms | control channel CACH | Standard. Reg follows the Aloha; the common slot counter is always 0 | C (CSC: S, two systems) |
| 3 | P_SYS_Parms | payload channel CACH | Standard. Payload channel type 0 (never composite); CSC 0 | C |
| 14 | Capacity Max activity: talkgroup | payload channel CACH, during a call, some systems only | Motorola | S |
| 15 | Capacity Max activity: channel | same | Motorola | S |

**SLCO 14.** d0-d2: the 24-bit talkgroup of a call on this carrier.

**SLCO 15 (Capacity Max form).**

| Data bits | Field | Mark |
|---|---|---|
| 0-11 (d0, d1.7-d1.4) | LPCN of this carrier | S |
| 12 (d1.3) | slot of the call, 0 = slot 1 | S |
| 13-23 | unknown, 0 in the capture | U |

The two alternate with P_SYS_Parms on the CACH of a carrier carrying a call, and together say "LPCN n slot s
carries talkgroup t". Captured on one system only. The follower may use them to confirm it is on the right carrier
and slot; it must not depend on them.

SLCO 15 is also the Capacity Plus rest channel short LC, whose d0 is 0x10. A Capacity Max carrier with LPCN
0x100-0x10F sends the same d0. Rule: on a carrier that has sent SLCO 2 or 3, or while following a Capacity Max
system, an SLCO 15 is never Capacity Plus. One decoder retuned away from a followed Tier III call on such an SLCO
15 until it learned this.

### 4.8 Voice link control

The trunking engine follows calls by burst activity, not by LC (dmr-trunking.md 6.1), so the LC matters for what the
screen shows. On a RAS system the full LCs fail their checks (section 7), so the radio shows the talkgroup and
source from the grant or call announcement.

| FLCO | FID | Where seen | Layout | Mark |
|---|---|---|---|---|
| 0x00 | 0x00 | header, terminator, embedded | standard group voice: octet 2 service options, octets 3-5 talkgroup, 6-8 source | C |
| 0x00 | 0x10 | header | the same layout | C |
| 0x03 | 0x00 | header, terminator | standard unit to unit | S |
| 0x10 | 0x10 | embedded, on RAS systems | group voice, standard layout, 24-bit IDs | C |
| 0x13 | 0x10 | embedded, on RAS systems | unit to unit, standard layout | S |
| 0x20 | 0x10 | embedded, one RAS system | group voice, standard layout, 24-bit IDs | C |
| 0x23 | 0x10 | expected by analogy, not captured | unit to unit | U |
| 0x14-0x17 | 0x10 | embedded, RAS systems | talker alias header and blocks 1-3, standard layout of FLCO 4-7 | S |
| 0x04-0x07 | 0x00 | embedded, non-RAS systems | standard talker alias | S |
| 0x08, 0x28, 0x29 | 0x10 | embedded | unknown; 0x28 seen once per call as 28 10 C0 0E 00 00 00 00 00 and 28 10 C0 12 00 00 00 00 00 | U |

The bits 0x10 and 0x20 of the FLCO mark an embedded LC whose 5-bit checksum is keyed (section 7); with them
cleared the FLCO is the standard one. FID 0x10 FLCO 0x04 and 0x07 are Capacity Plus call LCs
([capacity-plus.md](capacity-plus.md) 3.6); no capture shows them on Capacity Max (U). Service options are standard
(bit 6 privacy). An encrypted call sends a Motorola PI header (FID 0x10).

## 5. Channel numbers and frequencies

Grants, call announcements, adjacent-site broadcasts and SLCO 15 name channels by LPCN only. No Capacity Max capture or
decoder report shows a Chan_Freq broadcast, a CG_AP block or a grant with LPCN 0xFFF (S). Decoders ask their user for
an LPCN-to-frequency table to follow Capacity Max, or learn one by matching a grant with the call then heard on a
watched carrier. The codeplug must give that table (dmr-trunking.md 5, "Table");
the fixed formula of Annex C is not known to match any Capacity Max system (U).

| Fact | Value | Mark |
|---|---|---|
| Numbering | system-wide: one LPCN per repeater (both slots), distinct across sites | S |
| Range seen | 1 to 659 | C |
| Slot | carried beside the LPCN (grant bit 28, update field position, SLCO 15 bit 12) | C |
| Scanner numbering | as Tier III: some tools show (LPCN << 1 \| slot) + 1. The table lookup rule of dmr-trunking.md 5 applies | C |
| What the LPCN is in Motorola's configuration | probably the repeater's channel ID; not confirmed | U |

## 6. Procedures and timing

### 6.1 Hunt

As dmr-trunking.md 6.1, with these differences:

- Candidates are the site's programmed control channel frequencies, up to 4 per site (1.1), then the adjacent
  sites' control channels learned from C_BCAST.
- Confirm on the FID 0 C_ALOHA heard on slot 1 with the system's model and network. The FID 0x10 Aloha on slot 2
  confirms the same way (same C_SYScode), ignoring its PAR (4.2).
- On a RAS site no CSBK passes the standard CRC. With Accept invalid CRC the repetition rule of section 7 confirms
  within about 300 ms (the Aloha repeats every 120 ms on slot 1 and every 60 ms on slot 2). Without it, the radio
  can still learn from the CRC-8-checked C_SYS_Parms that its system is there, and should say so (9, "RAS hint").
- On a site whose control channel sleeps (6.5), the dwell must be at least the beacon interval plus 240 ms.

### 6.2 Camped

| Slot 1 of the control channel, idle | Slot 2, idle |
|---|---|
| C_ALOHA (FID 0) and C_BCAST Adjacent_Site alternate, one neighbor per broadcast in turn | FID 0x10 Aloha in every burst |
| C_SYS_Parms on the CACH | |

During calls slot 1 adds the grants (repeated) and the call announcements (repeated for the whole call), still
interleaved with Alohas: in the capture, each C_ALOHA and Adjacent_Site pair is followed by four call announcements or
grants, so the C_ALOHA comes every sixth slot-1 CSBK (360 ms). What slot 2 sends while it is granted to a call is
not captured (U).

The radio listens to both slots, as Tier III camping does. T_Nosig is restarted by valid PDUs of either slot.

### 6.3 Following

As dmr-trunking.md 6.1 (Grants, Follow), with these additions:

- A call announcement entry (4.5) for a listened talkgroup is a late-entry grant. The Tier III rule for late entry
  applies: not followed for a talkgroup call the user left, and not followed again for the re-grant hold (2 s) after
  leaving that call on that channel and slot. A grant with Late_Entry 0 is always followed.
- The grant repeated on the payload slot (4.4) names the call being followed: no move.
- A grant to slot 2 of the control channel's own repeater is followed like any other; the radio listens to that slot
  only and comes back to slot 1 on P_CLEAR. It is not a composite TSCC: the control channel never stops.
- Hang time is configurable per call type. MOTOTRBO radios may talk again during the hang on the same payload slot
  without a new grant, so the radio stays until P_CLEAR or TV_Inactive, as Tier III does.
- On a RAS system the voice LCs fail their checks; the call is still alive on burst activity, so nothing changes in
  the engine.

### 6.4 Multi-site

Standard: adjacent sites come from C_BCAST Adjacent_Site and are used as dmr-trunking.md 7.18 says. Vote_Now has not
been seen (U). A talkgroup call reaches a site only where a member of the talkgroup is registered. A listen-only
radio doesn't register, so at a site where no member is registered it hears none of that talkgroup's calls (C:
Motorola describes per-site registration; this follows from it). With Motorola's "Fast Start", a call may start at
some sites later than others; a call announcement or a repeated grant then names it.

### 6.5 Sleeping control channels

Motorola describes "shared" control channels that dekey while the site is idle and wake to send a 240 ms beacon at a
system-wide interval of 1 to 10 s (S, Motorola). Between beacons the radio hears nothing on the control channel.

| Rule | Value |
|---|---|
| T_Nosig on such a system | beacon interval + 1 s at least; the Tier III default of 5 s fails with intervals above about 4 s |
| Hunt dwell | beacon interval + 240 ms at least |
| Without a programmed interval | the Tier III values; such a site is lost and found again every beacon gap above T_Nosig |

Motorola notes its own radios may take about 5 minutes to find a shared control channel with a 2 s beacon. A
dedicated control channel transmits continuously, and Motorola calls it the default.

### 6.6 Timers and constants

| Name | Value | Mark |
|---|---|---|
| Aloha period, slot 1, idle | 120 ms (every second CSBK) | S |
| Aloha period, slot 1, during calls | 360 ms (every sixth CSBK) | S |
| Aloha period, slot 2, idle | 60 ms | S |
| Grant repeats at set-up, control channel | 2-6 | C |
| Grant repeats on the payload slot, before the header | 2-3 | C |
| P_CLEAR repeats after the terminator | 3 | S |
| Call announcement repeat | throughout the call, in runs of four slot-1 CSBKs between Aloha and Adjacent_Site pairs | S |
| Beacon interval (sleeping control channel) | 1-10 s, system-wide; beacon 240 ms | S |
| Hang time | configurable per call type (group, individual, emergency); value unknown | U |
| Random access limit (for reference) | about 10 s | S |

## 7. Restricted access (RAS)

Motorola's Restricted Access to System replaces the CRC of most bursts with a check computed from a system key, so
radios without the key reject them. Decoders see it on most Capacity Max systems they report (C).

| Fact | Mark |
|---|---|
| Keyed: CSBK CRC, data header and PI header CRC, voice LC header and terminator RS parity, embedded LC 5-bit checksum | C |
| Not keyed: short LC CRC-8, data blocks and packet CRC-32, reverse channel and single burst | C |
| Every BPTC(196,96) burst with a keyed check has reserved bit R(2) set (the second bit of the deinterleaved block; the first is R(3)); bursts without RAS have it clear | C |
| The keyed check of a CSBK depends on its content: a fixed CSBK repeats with the same check field, and each distinct CSBK has its own. It is not a fixed alternative mask | C |
| An embedded LC on a RAS system has bit 0x10 or 0x20 set in its FLCO (4.8) | C |
| Some Capacity Plus systems leave their trunking CSBKs unkeyed while keying LCs. Whether a Capacity Max system can do the same is unknown | U |

How the follower lives with it, using the mechanism the Tier III engine already has (dmr-trunking.md 6, "A bad
CRC"):

- **Accept invalid CRC** on the system takes a CSBK whose 12 octets repeat among recent failures. Capacity Max
  repeats nearly everything (Alohas every 60-120 ms, grants 2-6 times, P_CLEAR 3 times, call announcements for the
  whole call), so the radio camps, follows and returns, one repeat late. The engine stays listen-only while it
  depends on such PDUs; a receive-only follower loses nothing by that.
- **The window.** The Tier III rule compares with the last four failures across both slots. On a RAS control
  channel both slots fail every burst, so a slot-1 C_ALOHA repeats exactly four failures later and is taken at the
  edge of the window. During a call it repeats twelve failures later, and an Adjacent_Site broadcast cycling through
  N neighbors repeats 4N failures later: neither is ever taken. Keep the failure memory per slot, at least eight
  entries each, on a Capacity Max system.
- **R(2).** If the modem reports the BPTC reserved bits, a failure with R(2) set is a RAS candidate and one with it
  clear is a real error. Only RAS candidates should enter the repetition memory. If the modem doesn't report them,
  the repetition rule alone is safe enough: random errors rarely repeat 12 octets exactly.
- **Short LCs pass.** C_SYS_Parms and P_SYS_Parms carry MODEL, NET and SITE with a checked CRC-8 on a RAS system.
  The radio can trust them for "this is my system" and "this is another system" exactly as Tier III does today.
- Motorola's key, and how a decoder computes the keyed check, are out of scope.

## 8. Data and what to ignore

| Heard | Follower |
|---|---|
| PD_GRANT, TD_GRANT (FID 0, standard) | as Tier III (dmr-trunking.md 7.7); data to other radios is ignored |
| Data headers with MFID 0x10, encrypted data, LRRP | not trunking; the existing data service handles what it knows |
| Data-only repeaters (up to 6 per site) | granted by LPCN like any channel; a table entry the user may omit. A data grant to an unmapped LPCN is counted, not an error |
| FID 0x10 CSBKs with opcodes other than 0x19, 0x21, 0x22 | counted as known-vendor, no state change |
| Address 0xFAFAFA in data headers | seen on Capacity Max; meaning unknown (U) |

## 9. Mapping onto the Tier III engine

Capacity Max is the Tier III engine plus the following. None of it needs a second engine.

| Change | Why | Section |
|---|---|---|
| A system record flag (or system kind) "Capacity Max" | turns on the rest of this table; a plain Tier III system is unchanged | 1.3 |
| Opcode 0x19 with FID 0x10 is an Aloha of the system (confirm, T_Nosig, TSCC slot marking), with PAR ignored | slot 2 of the control channel sends only that | 4.2 |
| FID 0x10 CSBKs never count toward the "system of another kind" report (dmr-trunking.md 6.1, `T3_OTHER_FID_N`) on a Capacity Max system | its slot 2 sends FID 0x10 continuously | 2 |
| Decode opcodes 0x22 and 0x21 with FID 0x10 into late-entry talkgroup grants, one per nonzero entry | late entry on Advantage Mode sites happens only this way | 4.5 |
| Apply the late-entry rules (left call, 2 s hold) to those entries | the update repeats for the whole call | 6.3 |
| Accept invalid CRC: failure memory per slot, at least 8 deep; R(2) gating when the modem reports it | RAS control channels | 7 |
| RAS hint: hunting, nothing checked on CSBKs, but C_SYS_Parms of the selected system heard twice: show that the system is there and needs Accept invalid CRC | otherwise the user sees "Searching" forever | 6.1, 7 |
| T_Nosig and hunt dwell from the beacon interval | sleeping control channels | 6.5 |
| Never read SLCO 15 as Capacity Plus on a Tier III carrier | Capacity Max sends SLCO 15 with another meaning | 4.7 |
| Optional: use SLCO 14/15 to label the followed carrier | a check that the radio is on the call's slot | 4.7 |
| Show NET and SITE as sent; DMRLA 0 (no location area) | Motorola numbering | 1.1 |

Unchanged: grants, P_CLEAR, P_PROTECT, C_BCAST, channel plans (with the table required), adjacent sites, the
listen-only state on Reg = 1, fallback.

## 10. Test vectors

All hex is octets as the modem delivers them. For each captured CSBK the "standard CRC" column is the CRC-CCITT with
mask 0xA5A5 computed over its octets 0-9, verified independently for this spec. On a RAS system the captured CRC
differs from it; the decoder that logged them confirmed each captured CSBK with its keyed check. A test that needs a
CSBK passing the standard check uses octets 0-9 with the standard CRC ("constructed").

Systems: **A** a public capture (Small model, NET 1, SITE 3, color code 7, RAS); **B**, **E** decoder logs posted
publicly (color codes 0 and 7, RAS); **F** a Large NET 1 SITE 1 site, color code 12, RAS, from a decoder's test data
and a log; **D** a Large NET 3 SITE 15 site, from a log. Slot is the CSBK's slot on its carrier.

### 10.1 Control channel CSBKs

| Id | Octets 0-9 | Captured CRC | Standard CRC | Decoded |
|---|---|---|---|---|
| A1 | 99 00 09 00 F6 40 8F 00 00 00 | 07 7F | 52 1C | slot 1, C_ALOHA FID 0: version 2, active connection, Mask 0, SF 0, NRand_Wait 7, Reg 1, Backoff 6, C_SYScode 0x408F (Small, NET 1, SITE 3, PAR 3), MS 0 |
| A2 | 99 10 09 00 F6 40 8D 00 00 00 | 11 14 | EC 8A | slot 2, FID 0x10 Aloha: as A1, PAR 1 |
| A3 | A8 00 32 04 36 40 8F C0 00 01 | 82 1E | 49 91 | slot 1, C_BCAST Adjacent_Site: Small NET 1 SITE 1 on LPCN 1; Reg 1, Backoff 6, own code 0x408F |
| A4 | A8 00 32 04 56 40 8F C0 00 05 | 22 86 | 56 0D | as A3: SITE 2 on LPCN 5 |
| A5 | A8 00 32 04 96 40 8F C0 00 0C | 5B 63 | 79 14 | as A3: SITE 4 on LPCN 12 |
| A6 | A8 00 32 04 B6 40 8F C0 00 0E | FA 3E | 6C 5E | as A3: SITE 5 on LPCN 14 |
| A7 | B1 00 00 98 00 00 7D 00 01 59 | 05 88 | F0 81 | TV_GRANT: LPCN 9 slot 2, Late_Entry 0, talkgroup 125, source 345 |
| A8 | B1 00 00 90 00 00 7D 99 36 A9 | 8D 6C | F6 99 | TV_GRANT: LPCN 9 slot 1, talkgroup 125, source 10041001 |
| A9 | B3 00 00 98 98 CA 7D 00 01 23 | F9 F2 | 47 26 | PD_GRANT: LPCN 9 slot 2, target 10013309, source 291 |
| A10 | B3 00 00 F8 00 01 23 0F 47 2E | 44 AC | 65 0A | PD_GRANT: LPCN 15 slot 2, target 291, source 1001262 |
| A11 | A2 10 00 90 00 7D 00 00 00 00 | 30 3F | AA 69 | call announcement 0x22: LPCN 9 slot 1 none, slot 2 talkgroup 125; no channel B (the call of A7) |
| A12 | A2 10 00 91 F4 00 00 00 00 00 | C1 3B | B9 E9 | 0x22: LPCN 9 slot 1 talkgroup 125, slot 2 none (the call of A8) |
| A13 | A2 10 00 A0 00 7D 00 00 00 00 | AC F5 | F3 E4 | 0x22: LPCN 10 slot 2 talkgroup 125 (a call whose grant was not captured) |
| B1 | B1 00 29 38 58 5C C4 29 83 79 | 9A C1 | B7 49 | TV_GRANT: LPCN 659 slot 2, talkgroup 5790916, source 2720633 (heard on the payload slot) |
| E1 | B1 00 00 F8 00 00 7F 00 2A 89 | D0 BA | BF 92 | TV_GRANT: LPCN 15 slot 2, talkgroup 127, source 10889 |
| F1 | 99 00 09 00 F6 84 07 00 00 00 | 00 C8 | B0 59 | C_ALOHA FID 0: as A1 with C_SYScode 0x8407 (Large, NET 1, SITE 1, PAR 3) |
| F2 | 99 10 09 00 F6 84 05 00 00 00 | 16 A3 | 0E CF | slot 2, FID 0x10 Aloha: C_SYScode 0x8405 (PAR 1) |
| F3 | A8 00 34 20 96 84 07 C0 00 26 | C1 17 | 31 82 | Adjacent_Site: Large NET 1 SITE 4 on LPCN 38 |
| F4 | A2 10 00 E0 00 24 00 00 00 00 | FE A9 | 93 46 | slot 1, 0x22: LPCN 14 slot 2 talkgroup 36 |
| D1 | 99 10 09 00 F6 8C 3D 00 00 00 | 2B F1 | A5 C8 | FID 0x10 Aloha: C_SYScode 0x8C3D (Large, NET 3, SITE 15, PAR 1) |

### 10.2 Payload channel CSBKs

| Id | Octets 0-9 | Captured CRC | Standard CRC | Decoded |
|---|---|---|---|---|
| A14 | AE 00 00 01 00 00 7D FF FE CA | D1 75 | FA AE | P_CLEAR: LPCN 0, group, target talkgroup 125, source TSI; after the terminator, 3 times |
| A15 | AE 00 00 00 FF FE D4 FF FE CA | 56 6B | FF 8F | P_CLEAR: LPCN 0, individual flag, target ALLMSI, source TSI |
| E2 | AE 00 00 01 00 00 7F FF FE CA | C3 44 | 17 C6 | P_CLEAR: talkgroup 127 |

### 10.3 Constructed CSBKs (standard CRC, not captured)

| Id | Octets | Decoded |
|---|---|---|
| U1 | A2 10 00 90 00 7D 00 A3 20 00 48 43 | 0x22: LPCN 9 slot 2 talkgroup 125; LPCN 10 slot 1 talkgroup 200 |
| U2 | A1 10 29 30 00 00 00 58 5C C4 E5 41 | 0x21: LPCN 659, slot 1 none, slot 2 talkgroup 5790916 |
| U3 | A2 10 00 EF F0 24 00 00 00 00 88 13 | 0x22: LPCN 14 slot 1 talkgroup 1020, slot 2 talkgroup 36 |
| U4 | A1 to A15, B1, E1, E2, D1, F1-F4 with their standard CRC | as decoded above; CRC good |

### 10.4 Short LCs (CRC-8 good, captured)

| Id | SLCO | d0 d1 d2 | CRC-8 | Decoded |
|---|---|---|---|---|
| A16 | 2 | 40 8E 00 | CA | C_SYS_Parms: Small, NET 1, SITE 3, Reg 1, CSC 0 |
| A17 | 3 | 40 8C 00 | F6 | P_SYS_Parms: Small, NET 1, SITE 3, payload channel type 0, CSC 0 |
| F5 | 2 | 84 06 00 | F2 | C_SYS_Parms: Large, NET 1, SITE 1, Reg 1, CSC 0 |
| B2 | 3 | D0 08 00 | BD | P_SYS_Parms: Huge, NET 1, SITE 2, type 0, CSC 0 |
| B3 | 14 (E) | 58 5C C4 | 13 | activity: talkgroup 5790916 |
| B4 | 15 (F) | 29 38 00 | FA | activity: LPCN 659, slot 2 |
| B4x | 15 (F) | 29 38 00 | FB | CRC fails: dropped |

### 10.5 Voice LCs (layout only: all fail their check, RAS)

LC octets 0-8, then the three parity octets where captured.

| Id | Octets | Kind | Decoded |
|---|---|---|---|
| A18 | 00 00 00 00 00 7D 00 01 59 91 FB F0 | header | FLCO 0, FID 0, group 125 from 345 |
| A19 | 10 10 00 00 00 7D 00 01 59 | embedded | FLCO 0x10, FID 0x10: group 125 from 345 |
| A20 | 10 10 00 00 00 7D 99 36 A9 | embedded | group 125 from 10041001 (a 16-bit read would give 13993) |
| A21 | 28 10 C0 0E 00 00 00 00 00 | embedded | FLCO 0x28, unknown |
| B5 | 00 10 40 58 5C C4 29 83 79 1F C2 00 | header | FLCO 0, FID 0x10, privacy, group 5790916 from 2720633 |
| B6 | 20 10 40 58 5C C4 29 83 79 | embedded | FLCO 0x20: the same call |

### 10.6 Sequences for engine tests

Use the constructed (standard CRC) form unless the test is about RAS.

| Test | Feed | Expect |
|---|---|---|
| Camp | F1 on the programmed control channel, slot 1 | camped, Large NET 1 SITE 1 |
| Slot 2 Aloha | camped, then F2 on slot 2 | still camped; no "other system", no foreign-FID report; PAR 1 doesn't refuse a category B radio |
| Slot 2 Aloha alone | hunting, only F2 and D1 on slot 2 | F2 confirms (same system); D1 is another system (NET 3) |
| New call | camped on A1, talkgroup 125 listened, A7 | follow LPCN 9 slot 2 |
| Late entry | camped, talkgroup 125 listened, A13 | follow LPCN 10 slot 2 |
| Two-channel announcement | talkgroup 200 listened, 125 not, U1 | follow LPCN 10 slot 1 |
| Left call | following A13's call, user leaves it, A13 again within 2 s | not followed |
| 24-bit update | talkgroup 5790916 listened, U2 | follow LPCN 659 slot 2 |
| Unmapped | LPCN 659 not in the table, U2 | not followed; unmapped count 1, last LPCN 659 |
| Grant on the payload slot | following A7's call, A7 on the payload slot | no change |
| Return | following, A14 on the call's slot | return to the control channel |
| RAS strict | A1, A2 as captured (CRC fails), Accept invalid CRC off | not camped; A16 twice: RAS hint for the selected system |
| RAS accepted | A1, A2, A1, A2 as captured, Accept invalid CRC on | camped, listen-only |
| RAS window | A1, A2, A3, A2, A4, A2, A5, A2, A6, A2, A1, A2, A3 as captured, alternating slot 1 and slot 2 | with per-slot memory of 8, A1 and A3 are taken on their second arrival; with one shared memory of 4 neither is |
| SLCO 15 on Tier III | following a call, A17 then B4 | B4 is a Capacity Max activity update, never a Capacity Plus rest channel; no retune |
| Short LC check | B4x | dropped |

## 11. Open questions

1. Opcode 0x21: no capture. Its bits 28-31, and whether Open System Mode sends it at all.
2. Opcode 0x22 channel B: never nonzero in a capture. Whether private calls, emergencies or all-calls ever appear in
   an update, and how they are marked.
3. How Advantage Mode announces ongoing calls to talkgroups that don't fit 10 bits (above 1020 or 1023): late-entry
   grants, opcode 0x21, or nothing.
4. The meaning of PAR 1 in the FID 0x10 Aloha, and whether the FID 0 Aloha can ever be absent (a site sending only
   FID 0x10 Alohas, as one partial log suggests).
5. SLCO 14 and 15: which systems send them, SLCO 15 bits 13-23, and whether they ever appear on the control channel.
6. FID 0x10 FLCO 0x08, 0x28 and 0x29, and the other FID 0x10 CSBK opcodes (0x20-0x23 range).
7. Whether a Capacity Max site ever sends Chan_Freq, CG_AP or Vote_Now, and what an LPCN is in Motorola's
   configuration.
8. Whether a RAS Capacity Max site may leave its trunking CSBKs unkeyed, as some Capacity Plus sites do.
9. The beacon interval and sleeping control channel on air: no capture of one; whether Aloha or C_SYS_Parms timing
   tells the radio the interval.
10. Hang time values, and whether the payload slot carries anything but idle bursts during the hang.
11. Data revert behavior on Capacity Max and the 0xFAFAFA address.
12. All captures here come from RAS systems; a non-RAS Capacity Max capture would confirm the standard checks on
    air.
