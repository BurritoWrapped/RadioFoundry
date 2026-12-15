<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The RadioFoundry Authors -->

# P25 voice encryption

Phase 1 voice encrypted with AES-256, as the block encryption protocol (TIA-102.AAAD) defines it. Code:
`core/p25/p25_crypt.c` (`CONFIG_P25_DECRYPT`). Test: `tests/host/p25CryptTest.c`, against the standard's own
examples. Section numbers below are AAAD's.

Covered: ALGID 0x84 (AES-256), Phase 1 (FDMA) voice, its link control and low speed data. Not covered:

| What | Why |
|---|---|
| DES-OFB (0x81), TDEA (0x83) | AAAD annexes A and B describe them; no DES in the tree yet |
| Phase 2 (TDMA) voice | needs the AAAD addendum for half-rate frames, not available |
| ADP (0xAA) | not a TIA algorithm; no public description |
| Packet data | not received at all ([p25.md](p25.md)) |

## 1. What the air carries

| Field | Where | Use |
|---|---|---|
| ALGID | header, LDU2 encryption sync | 0x80 clear; 0x84 AES-256 |
| Key ID | header, LDU2 encryption sync | picks the traffic key (0x0000: the default key) |
| MI, 72 bits | header, LDU2 encryption sync | MI(71) sent first. MI(71)-MI(8) are the 64 bits the protocol uses; MI(7)-MI(0) are reserved, sent 0 |

A clear call has ALGID 0x80, key ID 0 and an all-zero MI (5.1). An all-zero MI never starts an encrypted call: the MI
sequence would stay at zero (3.1).

## 2. MI sequence (3)

A 64-bit LFSR with characteristic polynomial 1 + x^15 + x^27 + x^38 + x^46 + x^62 + x^64. In our terms: the MI is a
64-bit integer with MI(71) as its most significant bit; one shift moves it left by one and puts the XOR of bits 14,
26, 37, 45, 61 and 63 (zero based) into bit 0. The next MI is the current one shifted 64 times.

| Superframe | MI that starts its keystream | Where the receiver gets it |
|---|---|---|
| First | the header's MI (the IV) | the HDU |
| k + 1 | the next MI after superframe k's | superframe k's LDU2, or computed |

So each LDU2 announces the MI of the superframe after it. A receiver that missed the header decrypts from the
superframe after the first LDU2 it reads; the LDU1 and LDU2 before that stay encrypted. Example: the header's MI
1234567890ABCDEF is followed by 6FE2802AA403828B, FF35B1909449B835, 7EADFBE0D23ECDDF (table 3-1).

## 3. Keystream (4)

AES-256 in output feedback mode, the cipher always run in its encrypt direction (4.1), key bytes in order K(0) first
(annex C).

1. The 128-bit input block is the superframe's MI followed by the next MI (4.2): the 64-bit register widened to 128
   bits, shifted 64 more times with the LFSR rule on its right half. For 1234567890ABCDEF:
   1234567890ABCDEF 6FE2802AA403828B.
2. Encrypt it. This first output is discarded (4.1, 5.2).
3. Encrypt the previous output 14 more times. The 14 outputs, 16 octets each in order, are the superframe's
   keystream; its first 213 octets are used, the last 11 are not (5.2).

Annex C.4 gives the first output and all 14 keystream blocks for a key and MI; the test checks them.

## 4. Where each octet goes (5.3)

The keystream's octets, numbered from 0 after the discarded block, in order:

| Octets | Part |
|---|---|
| 0-2 | reserved: not used |
| 3-10 | link control, octets 1-8 |
| 11-98 | LDU1 voice frames 1-8, 11 octets each |
| 99-100 | low speed data, LDU1's 2 octets |
| 101-111 | LDU1 voice frame 9 |
| 112-199 | LDU2 voice frames 10-17 |
| 200-201 | low speed data, LDU2's 2 octets |
| 202-212 | LDU2 voice frame 18 |

LDU1 takes octets 0-111 and LDU2 112-212: LDU2's encryption sync is never encrypted, so a late receiver can read it.

**Voice frame.** The 88 vocoder bits are grouped into 11 octets: u0 (12 bits), u1 (12), u2 (12), u3 (12), u4 (11),
u5 (11), u6 (11), u7 (7), each word most significant bit first, one after another (table 5-4). That is exactly our
frame layout (`P25_IMBE_BYTES`, `core/fec/imbe_frame.h`), so a frame's 11 octets are XORed with its 11 keystream
octets as they are. The encryption applies to the vocoder bits, before the frame's error coding on transmit and
after its decoding on receive.

**Link control.** The 72-bit LC is our 9 octets: the format octet, then 8. Its rightmost 64 bits, octets 1-8, are the
8 encrypted octets (table 5-3). They are encrypted only when the format octet's P flag (bit 7, "protected",
TIA-102.AABF) is set; with P clear the LC goes in the clear even in an encrypted call, and its keystream octets are
skipped. AAAD's example has P clear: its LC passes unchanged.

**Low speed data.** The 4 octets of a superframe, 2 in each LDU, in the order sent, each before its (16,8) code.

## 5. In the receiver

| Item | Rule |
|---|---|
| Key | the traffic key of the call's ALGID and key ID ([p25-keyload.md](p25-keyload.md) 4) |
| Keystream | made once a superframe, at its LDU1, from the MI that starts it (2) |
| Voice | each frame XORed after its FEC decode, before the vocoder |
| LC | octets 1-8 XORed before the LC is parsed, when P is set |
| No key, an ALGID not supported, no MI yet | the voice is not played, as before |

A keystream is 213 octets and the AES key schedule 240, per call.

## 6. Test vectors

From AAAD, all checked in `tests/host/p25CryptTest.c`:

| Vector | Source |
|---|---|
| 23 MIs after 1234567890ABCDEF | table 3-1 |
| Input block, first output, 14 keystream blocks | annex C.4 |
| LDU1 plain text (LC, frames 1-9, LSD) | annex A.4 (the same plain text serves every annex) |
| LDU1 cipher text | annex C.4 |

The copy of the standard used was an OCR text. Damaged values were recovered from the algorithm, each one confirmed
by the values after it; the test file lists them.
