#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""p25_keyload: take P25 keys from a key fill program and write them into a codeplug image, no radio needed.

    p25_keyload.py CODEPLUG.bin [-o OUT.bin] [--bind ADDR] [--port 49644] [--rsi N]
    p25_keyload.py CODEPLUG.bin --list
    p25_keyload.py --self-test

Answers P25 manual rekeying over UDP as a radio on RadioFoundry does (docs/spec/p25-keyload.md): point the fill
program's network (DLI) target at this host and port 49644, then load or erase keys, or zeroize. Each change is
written to OUT.bin at once (the input file when -o is not given), so the image is ready for the Codeplug Editor,
Restore, cps_client.py or TFTP whenever the program stops. Ctrl-C ends it.

The keys go in the codeplug settings area (docs/spec/codeplug-settings.md, image 0xE000-0xEFFF) as traffic keys of
the P25 key system (p25-keyload.md 4), the same records the radio writes. CODEPLUG.bin is any image with that area
at its file offset: a cps_client.py read, a TFTP codeplug.bin or a Codeplug Editor save. The rest of the image is
copied unchanged.

Keys encrypted under a KEK are refused, as on the radio. Nothing printed or sent back carries key material; the
image itself holds the keys in the clear, so treat it as a secret.
"""
import argparse
import base64
import hashlib
import hmac
import http.server
import json
import os
import re
import secrets
import socket
import struct
import sys
import tempfile
import threading
import zlib

PORT = 49644
AREA = 0xE000                   # the codeplug settings area in the image
SECTOR = 4096
KV_MAGIC = b"RFKV"
KV_HDR = 16

KEY_SYSTEM = 0x0100             # system n's record
KEY_TRAFFIC = 0x1900            # traffic keys, 0x1900-0x1CFF
TRAFFIC_MAX = 0x0400
SYSTEMS_MAX = 0xFF
SYSTEMS_RUN = 8                 # system numbers a radio runs
SYS_HDR = 28
SYS_TX = 0x02                   # system flags: transmit allowed
NAME_LEN = 16
SYSTYPE_P25 = 2
SYSTEM_NAME = b"P25 Keys"
KEY_REC_HDR = 8                 # system, ALGID, key ID (2 LE), flags, keyset, SLN (2 LE)
FLAG_KEK = 0x10

PREAMBLE = 14
KMM_HDR = 10
MFID_STD, MFID_90 = 0x00, 0x90
ALGID_CLEAR = 0x80
KEY_MAX = 32
ITEMS_MAX = 16

INV_CMD, INV_RSP = 0x0D, 0x0E
MODIFY_KEY, NAK, REKEY_ACK = 0x13, 0x16, 0x1D
ZEROIZE_CMD, ZEROIZE_RSP = 0x21, 0x22
SESSION = 0x31

INV_ACTIVE_KSET, INV_RSI_ITEMS, INV_KSET_TAGGING = 0x02, 0x0B, 0xF9
INV_ACTIVE_KEYS, INV_MNP, INV_KMF_RSI = 0xFD, 0xFE, 0xFF

ST_OK, ST_NOT_DONE, ST_NO_ITEM, ST_BAD_MSG_ID = 0x00, 0x01, 0x02, 0x03
ST_NO_MEMORY, ST_NO_DECRYPT, ST_BAD_ALG_ID, ST_BAD_MFID = 0x05, 0x06, 0x09, 0x0A

KEYSET_KEK = 0xFF
KEY_LEN = {0x81: 8, 0x83: 24, 0x84: 32, 0xAA: 5}    # DES-OFB, triple DES, AES-256, ADP
ALG_NAME = {0x81: "DES-OFB", 0x83: "3DES", 0x84: "AES-256", 0xAA: "ADP"}

# session control: (version, opcode) -> answer
SESSION_ACK = {
    (1, 0x01): 0x02, (1, 0x08): 0x09, (1, 0x03): 0x03, (1, 0x04): 0x05, (1, 0x06): 0x07,
    (0, 0x01): 0x02, (0, 0x03): 0x03, (0, 0x04): 0x05, (0, 0x06): 0x07,
}


class AreaError(Exception):
    pass


# ---- the codeplug settings area ----

class Area:
    """The settings area's entries, in their stored order, and how to write them back"""

    def __init__(self, sector):
        b = bytes(sector)
        self.entries = []           # [key, value]
        self.reserved = b"\0" * 4
        self.hdr = KV_HDR
        if b[:4] != KV_MAGIC:
            return                  # empty or another tool's bytes: a new area
        if b[4] > 1:
            raise AreaError("the codeplug settings area is of a newer version, so this tool won't rewrite it")
        if b[4] != 1:
            return
        hdr, n = b[5], int.from_bytes(b[6:8], "little")
        if hdr < KV_HDR or hdr + n > SECTOR or zlib.crc32(b[hdr:hdr + n]) != int.from_bytes(b[8:12], "little"):
            return
        entries, at = [], hdr
        while at < hdr + n:
            if hdr + n - at < 4:
                return
            k, ln = struct.unpack_from("<HH", b, at)
            if ln > hdr + n - at - 4:
                return
            entries.append([k, b[at + 4:at + 4 + ln]])
            at += 4 + ln
        self.entries, self.reserved, self.hdr = entries, b[12:16], hdr
        self.header_tail = b[KV_HDR:hdr]

    def get(self, key):
        for k, v in self.entries:
            if k == key:
                return v
        return None

    def items(self, lo, hi):
        return [(k, v) for k, v in self.entries if lo <= k <= hi]

    def set(self, key, value):
        for e in self.entries:
            if e[0] == key:
                e[1] = bytes(value)
                return
        self.entries.append([key, bytes(value)])

    def remove(self, key):
        self.entries = [e for e in self.entries if e[0] != key]

    def encode(self):
        data = b"".join(struct.pack("<HH", k, len(v)) + v for k, v in self.entries)
        if self.hdr + len(data) > SECTOR:
            raise AreaError("the codeplug settings area is full")
        tail = getattr(self, "header_tail", b"")
        head = KV_MAGIC + bytes([1, self.hdr]) + struct.pack("<HI", len(data), zlib.crc32(data)) + self.reserved
        out = head + tail + data
        return out + b"\xff" * (SECTOR - len(out))


def name_check(name):
    """A record name's 16-bit check (channel-modes.md 2.2)"""
    h = 2166136261
    ended = False
    for c in name[:NAME_LEN].ljust(NAME_LEN, b"\0"):
        ended = ended or c in (0x00, 0xFF)
        h = ((h ^ (0 if ended else c)) * 16777619) & 0xFFFFFFFF
    return (h ^ (h >> 16)) & 0xFFFF


# ---- the P25 key system ----

class KeyStore:
    """P25 keys in an Area, as core/p25/p25_keystore.c keeps them"""

    def __init__(self, area):
        self.area = area

    def system(self):
        """(the P25 key system's number or None, the lowest free number a radio runs or None)"""
        used, found = set(), None
        for k, v in self.area.items(KEY_SYSTEM, KEY_SYSTEM + SYSTEMS_MAX - 1):
            n = k - KEY_SYSTEM
            used.add(n)
            if len(v) >= 1 and v[0] == SYSTYPE_P25 and (found is None or n < found):
                found = n
        free = next((n for n in range(SYSTEMS_RUN) if n not in used), None)
        return found, free

    def keys(self):
        """[(slot, record)] of the P25 key system, by slot"""
        system, _ = self.system()
        if system is None:
            return []
        return sorted((k - KEY_TRAFFIC, v) for k, v in self.area.items(KEY_TRAFFIC, KEY_TRAFFIC + TRAFFIC_MAX - 1)
                      if KEY_REC_HDR <= len(v) <= KEY_REC_HDR + KEY_MAX and v[0] == system)

    @staticmethod
    def info(rec):
        """(keyset, SLN, ALGID, key ID, KEK) of a record"""
        return rec[5], int.from_bytes(rec[6:8], "little"), rec[1], int.from_bytes(rec[2:4], "little"), \
            bool(rec[4] & FLAG_KEK)

    def apply(self, items):
        """Load or erase items (dicts: keyset, alg, sln, key_id, kek, erase, key); their statuses"""
        status = [ST_OK] * len(items)
        system, free = self.system()
        if system is None:
            if free is None:
                return [ST_NO_MEMORY] * len(items)
            system = free
            rec = bytearray(SYS_HDR)
            rec[0] = SYSTYPE_P25
            rec[1] = SYS_TX
            name = SYSTEM_NAME.ljust(NAME_LEN, b"\xff")
            rec[10:12] = name_check(name).to_bytes(2, "little")
            rec[12:28] = name
            self.area.set(KEY_SYSTEM + system, rec)     # transmit allowed, no identity
        used = {k - KEY_TRAFFIC for k, _ in self.area.items(KEY_TRAFFIC, KEY_TRAFFIC + TRAFFIC_MAX - 1)}
        slot = [None] * len(items)
        for s, v in self.keys():
            for i, it in enumerate(items):
                if slot[i] is None and v[5] == it["keyset"] and int.from_bytes(v[6:8], "little") == it["sln"]:
                    slot[i] = s
        for i, it in enumerate(items):
            if it["erase"]:
                if slot[i] is None:
                    status[i] = ST_NO_ITEM
                else:
                    self.area.remove(KEY_TRAFFIC + slot[i])
                continue
            if slot[i] is None:
                slot[i] = next((s for s in range(TRAFFIC_MAX) if s not in used), None)
                if slot[i] is None:
                    status[i] = ST_NO_MEMORY
                    continue
                used.add(slot[i])
            rec = bytes([system, it["alg"]]) + it["key_id"].to_bytes(2, "little") + \
                bytes([FLAG_KEK if it["kek"] else 0, it["keyset"]]) + it["sln"].to_bytes(2, "little") + it["key"]
            self.area.set(KEY_TRAFFIC + slot[i], rec)
        return status

    def zeroize(self):
        for s, _ in self.keys():
            self.area.remove(KEY_TRAFFIC + s)


# ---- the KMM engine ----

class Receiver:
    """One P25 key fill target: answers each DLI datagram (p25-keyload.md 1-3) over a KeyStore.
    changed is set when a datagram changed the keys"""

    def __init__(self, store, rsi=0xFFFFFF):
        self.store = store
        self.rsi = rsi
        self.changed = False
        self.log = []

    def _finish(self, mfid, to_rsi, msg_id, body):
        pre = bytes([0, mfid, ALGID_CLEAR]) + b"\0" * 11
        hdr = bytes([msg_id]) + struct.pack(">H", len(body) + 7) + b"\0" + to_rsi.to_bytes(3, "big") + \
            self.rsi.to_bytes(3, "big")
        return pre + hdr + bytes(body)

    def handle(self, d):
        """The reply to datagram d, or None"""
        if len(d) < PREAMBLE + KMM_HDR or d[0] != 0:
            return None
        k = d[PREAMBLE:]
        body_len = struct.unpack_from(">H", k, 1)[0] - 7
        if body_len < 0 or PREAMBLE + KMM_HDR + body_len > len(d):
            return None
        mfid, to_rsi, msg = d[1], int.from_bytes(k[7:10], "big"), k[0]
        b = k[KMM_HDR:KMM_HDR + body_len]

        def reply(msg_id, body):
            return self._finish(mfid, to_rsi, msg_id, body)

        def nak(msg_id, st):
            return reply(NAK, bytes([msg_id, 0, 0, st]))

        if mfid not in (MFID_STD, MFID_90):
            mfid = MFID_STD
            return nak(msg, ST_BAD_MFID)
        if msg == SESSION:
            return self._session(b, reply, nak)
        if msg == INV_CMD:
            return self._inventory(b, reply, nak)
        if msg == MODIFY_KEY:
            return self._modify(b, reply, nak)
        if msg == ZEROIZE_CMD:
            self.store.zeroize()
            self.changed = True
            self.log.append("zeroized")
            return reply(ZEROIZE_RSP, b"")
        return nak(msg, ST_BAD_MSG_ID)

    def _session(self, b, reply, nak):
        if len(b) < 3:
            return None
        ack = SESSION_ACK.get((b[0], b[1]))
        if ack is None:
            return nak(SESSION, ST_NOT_DONE)
        if b[0] == 1:
            typed = len(b) >= 5 and b[3] != 0
            return reply(SESSION, bytes([1, ack, 2, 1 if typed else 0]) + (bytes([b[4]]) if typed else b""))
        return reply(SESSION, bytes([0, ack, 2]))

    def _keysets(self, with_kek):
        out = []
        for _, rec in self.store.keys():
            keyset, _, _, _, kek = KeyStore.info(rec)
            if (with_kek or not kek) and keyset not in out and len(out) < 16:
                out.append(keyset)
        return out

    def _inventory(self, b, reply, nak):
        if len(b) < 1:
            return nak(INV_CMD, ST_NOT_DONE)
        t = b[0]
        if t == INV_ACTIVE_KSET:
            ks = self._keysets(False) or [1]
            return reply(INV_RSP, bytes([t]) + struct.pack(">H", len(ks)) + bytes(ks))
        if t == INV_ACTIVE_KEYS:
            if len(b) < 6:
                return nak(INV_CMD, ST_NOT_DONE)
            marker, most = int.from_bytes(b[1:4], "big"), min(struct.unpack_from(">H", b, 4)[0], 80)
            keys = self.store.keys()
            page = keys[marker:marker + most]
            nxt = marker + most if marker + most < len(keys) else 0
            out = bytes([t]) + nxt.to_bytes(3, "big") + struct.pack(">H", len(page))
            for _, rec in page:
                keyset, sln, alg, key_id, _ = KeyStore.info(rec)
                out += bytes([keyset]) + struct.pack(">H", sln) + bytes([alg]) + struct.pack(">H", key_id)
            return reply(INV_RSP, out)
        if t == INV_KSET_TAGGING:
            ks = self._keysets(True)
            out = bytes([t]) + struct.pack(">H", len(ks))
            for k in ks:
                out += bytes([0x80 if k == KEYSET_KEK else 0, k, 0])
            return reply(INV_RSP, out)
        if t == INV_RSI_ITEMS:
            return reply(INV_RSP, bytes([t]) + struct.pack(">H", 1) + self.rsi.to_bytes(3, "big") + b"\0\0")
        if t == INV_KMF_RSI:
            return reply(INV_RSP, bytes([t]) + b"\xff\xff\xff")
        if t == INV_MNP:
            return reply(INV_RSP, bytes([t]) + b"\0\0")
        return nak(INV_CMD, ST_NOT_DONE)

    def _modify(self, b, reply, nak):
        if len(b) < 9:
            return nak(MODIFY_KEY, ST_NOT_DONE)
        if b[0] != 0 or b[1] != 0 or b[2] != ALGID_CLEAR:
            self.log.append("refused keys encrypted under a KEK")
            return nak(MODIFY_KEY, ST_NO_DECRYPT)
        keyset, alg, klen, count = b[5], b[6], b[7], b[8]
        if klen > KEY_MAX:
            return nak(MODIFY_KEY, ST_NOT_DONE)
        if count > ITEMS_MAX:
            return nak(MODIFY_KEY, ST_NO_MEMORY)
        if len(b) != 9 + count * (5 + klen):
            return nak(MODIFY_KEY, ST_NOT_DONE)
        need = KEY_LEN.get(alg, 0)
        items, status = [], []
        for i in range(count):
            p = b[9 + i * (5 + klen):9 + (i + 1) * (5 + klen)]
            it = {"keyset": keyset, "alg": alg, "kek": bool(p[0] & 0x80), "erase": bool(p[0] & 0x20),
                  "sln": struct.unpack_from(">H", p, 1)[0], "key_id": struct.unpack_from(">H", p, 3)[0],
                  "key": bytes(p[5:])}
            st = ST_OK
            if not it["erase"]:
                if alg == ALGID_CLEAR:
                    st = ST_BAD_ALG_ID
                elif klen == 0 or (need and klen != need):
                    st = ST_NOT_DONE
            items.append(it)
            status.append(st)
        good = [i for i, st in enumerate(status) if st == ST_OK]
        if good:
            got = self.store.apply([items[i] for i in good])
            for i, st in zip(good, got):
                status[i] = st
            self.changed = True
        out = bytes([MODIFY_KEY, count])
        for it, st in zip(items, status):
            out += bytes([alg]) + struct.pack(">H", it["key_id"]) + bytes([st])
            what = "erase" if it["erase"] else ("KEK" if it["kek"] else "TEK")
            self.log.append(f"{what} keyset {it['keyset']} SLN 0x{it['sln']:04X} "
                            f"{ALG_NAME.get(alg, f'ALGID 0x{alg:02X}')} key ID 0x{it['key_id']:04X}: "
                            f"{'ok' if st == ST_OK else f'refused, status 0x{st:02X}'}")
        return reply(REKEY_ACK, out)


# ---- the image ----

def load_image(path):
    with open(path, "rb") as f:
        img = bytearray(f.read())
    if len(img) < AREA + SECTOR:
        raise AreaError(f"{path} is {len(img)} bytes: too short to hold the codeplug settings area at 0x{AREA:X}")
    return img


def save_image(path, img, area):
    img[AREA:AREA + SECTOR] = area.encode()
    d = os.path.dirname(os.path.abspath(path))
    fd, tmp = tempfile.mkstemp(dir=d, prefix=".p25_keyload-")
    try:
        with os.fdopen(fd, "wb") as f:
            f.write(img)
        os.chmod(tmp, 0o600)
        os.replace(tmp, path)
    except BaseException:
        os.unlink(tmp)
        raise


def list_keys(store):
    system, _ = store.system()
    if system is None:
        print("no P25 key system")
        return
    keys = store.keys()
    print(f"P25 key system {system}: {len(keys)} keys")
    for slot, rec in keys:
        keyset, sln, alg, key_id, kek = KeyStore.info(rec)
        print(f"  slot {slot:4d}  keyset {keyset:3d}  SLN 0x{sln:04X}  {'KEK' if kek else 'TEK'}  "
              f"{ALG_NAME.get(alg, f'ALGID 0x{alg:02X}'):8s}  key ID 0x{key_id:04X}  {len(rec) - KEY_REC_HDR} octets")


class Target:
    """The image being filled: each datagram goes to the Receiver, and a change is saved at once"""

    def __init__(self, path, out, rsi):
        self.out = out
        self.img = load_image(path)
        self.area = Area(self.img[AREA:AREA + SECTOR])
        self.rx = Receiver(KeyStore(self.area), rsi)
        self.lock = threading.Lock()

    def datagram(self, d, who):
        """The reply to datagram d (None: no reply), logged under who"""
        with self.lock:
            rx = self.rx
            rx.changed = False
            try:
                r = rx.handle(d)
                if rx.changed:
                    save_image(self.out, self.img, self.area)
            finally:
                for line in rx.log:
                    print(f"{who}: {line}")
                rx.log.clear()
            if rx.changed:
                print(f"  saved {self.out}")
            return r


def serve(args):
    t = Target(args.codeplug, args.output or args.codeplug, args.rsi)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((args.bind, args.port))
    print(f"listening on {args.bind}:{args.port}, writing keys to {t.out}; Ctrl-C ends")
    list_keys(t.rx.store)
    try:
        while True:
            d, peer = sock.recvfrom(2048)
            r = t.datagram(d, peer[0])
            if r:
                sock.sendto(r, peer)
    except KeyboardInterrupt:
        print()
        list_keys(t.rx.store)


# ---- AES-256-GCM and HKDF-SHA256, standard library only ----

def _aes_tables():
    sbox = [0] * 256
    p = q = 1
    while True:            # walk the multiplicative group: p by 3, q by 1/3 (FIPS-197 5.1.1)
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4)
        sbox[p] = (x ^ 0x63) & 0xFF
        if p == 1:
            break
    sbox[0] = 0x63
    return sbox


_SBOX = _aes_tables()


def _xt(a):
    return ((a << 1) ^ (0x1B if a & 0x80 else 0)) & 0xFF


class AES256:
    """AES-256 block encryption (FIPS-197), the only direction GCM needs"""

    def __init__(self, key):
        if len(key) != 32:
            raise ValueError("AES-256 takes a 32-byte key")
        w = [list(key[i:i + 4]) for i in range(0, 32, 4)]
        rcon = 1
        for i in range(8, 60):
            t = list(w[i - 1])
            if i % 8 == 0:
                t = [_SBOX[b] for b in t[1:] + t[:1]]
                t[0] ^= rcon
                rcon = _xt(rcon)
            elif i % 8 == 4:
                t = [_SBOX[b] for b in t]
            w.append([a ^ b for a, b in zip(w[i - 8], t)])
        self.rk = [sum(w[r * 4:r * 4 + 4], []) for r in range(15)]

    def encrypt(self, block):
        s = [b ^ k for b, k in zip(block, self.rk[0])]
        for r in range(1, 15):
            s = [_SBOX[b] for b in s]
            s = [s[(i + 4 * (i % 4)) % 16] for i in range(16)]      # shift rows (column-major state)
            if r != 14:
                m = []
                for c in range(4):
                    a0, a1, a2, a3 = s[4 * c:4 * c + 4]
                    t = a0 ^ a1 ^ a2 ^ a3
                    m += [a0 ^ t ^ _xt(a0 ^ a1), a1 ^ t ^ _xt(a1 ^ a2), a2 ^ t ^ _xt(a2 ^ a3), a3 ^ t ^ _xt(a3 ^ a0)]
                s = m
            s = [b ^ k for b, k in zip(s, self.rk[r])]
        return bytes(s)


_GCM_R = 0xE1 << 120


def _gmul(x, y):
    z = 0
    for i in range(127, -1, -1):
        if (x >> i) & 1:
            z ^= y
        y = (y >> 1) ^ _GCM_R if y & 1 else y >> 1
    return z


class AuthError(Exception):
    pass


class AESGCM:
    """AES-256-GCM with a 12-byte nonce and a 16-byte tag (NIST SP 800-38D)"""

    def __init__(self, key):
        self.aes = AES256(key)
        self.h = int.from_bytes(self.aes.encrypt(bytes(16)), "big")

    def _ghash(self, aad, ct):
        y = 0
        for data in (aad, ct):
            for i in range(0, len(data), 16):
                y = _gmul(y ^ int.from_bytes(data[i:i + 16].ljust(16, b"\0"), "big"), self.h)
        return _gmul(y ^ ((len(aad) * 8) << 64 | len(ct) * 8), self.h)

    def _ctr(self, nonce, data):
        out = bytearray()
        for i in range(0, len(data), 16):
            ks = self.aes.encrypt(nonce + (2 + i // 16).to_bytes(4, "big"))
            out += bytes(a ^ b for a, b in zip(data[i:i + 16], ks))
        return bytes(out)

    def _tag(self, nonce, aad, ct):
        s = self.aes.encrypt(nonce + b"\0\0\0\1")
        return (self._ghash(aad, ct) ^ int.from_bytes(s, "big")).to_bytes(16, "big")

    def encrypt(self, nonce, plain, aad):
        ct = self._ctr(nonce, plain)
        return ct + self._tag(nonce, aad, ct)

    def decrypt(self, nonce, sealed, aad):
        if len(sealed) < 16:
            raise AuthError()
        ct, tag = sealed[:-16], sealed[-16:]
        if not hmac.compare_digest(self._tag(nonce, aad, ct), tag):
            raise AuthError()
        return self._ctr(nonce, ct)


def hkdf_sha256(ikm, salt, info, length):
    """RFC 5869"""
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    out, t, i = b"", b"", 1
    while len(out) < length:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t
        i += 1
    return out[:length]


# ---- the kfd-dli.v1 helper (the web keyloader's local side) ----

SUBPROTOCOL = "kfd-dli.v1"
HELPER_PORTS = (23445, 31114, 31238, 34672, 44757)
HELPER_VERSION = "rfoundry-p25_keyload 1"
MAX_DATAGRAM = 4096
REC_OUTER = 0x10
HELLO_C, HELLO_S = 0x01, 0x02
REC_READY, REC_CONFIRM, REC_TXRX, REC_REPLY, REC_ERROR = 0x20, 0x21, 0x30, 0x31, 0x3F
ERR_TIMEOUT, ERR_SEND, ERR_FATAL, ERR_TOO_LARGE = 1, 2, 3, 4
COUNTER_MAX = (1 << 64) - 1
SESSION_IDLE_S = 900
WS_GUID = b"258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
WS_MAX_MESSAGE = 1 + 1 + MAX_DATAGRAM + 16 + 64

_IPV4 = re.compile(r"^(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})$")


def allowed_radio_address(host):
    """The page's own rule (isAllowedRadioAddress): a canonical private, link-local or loopback IPv4 literal"""
    m = _IPV4.match(host) if isinstance(host, str) else None
    if not m:
        return False
    a, b, c, d = (int(x) for x in m.groups())
    if max(a, b, c, d) > 255:
        return False
    return a in (10, 127) or (a == 172 and 16 <= b <= 31) or (a == 192 and b == 168) or (a == 169 and b == 254)


def _nonce(counter):
    return b"\0" * 4 + counter.to_bytes(8, "big")


def seal_record(gcm, counter, rtype, body):
    if counter >= COUNTER_MAX:
        raise AuthError()
    return bytes([REC_OUTER]) + gcm.encrypt(_nonce(counter), bytes([rtype]) + bytes(body), SUBPROTOCOL.encode())


def open_record(gcm, counter, rec):
    """(type, body); AuthError for anything that isn't a record sealed at exactly counter"""
    if len(rec) < 2 + 16 or rec[0] != REC_OUTER or counter >= COUNTER_MAX:
        raise AuthError()
    plain = gcm.decrypt(_nonce(counter), rec[1:], SUBPROTOCOL.encode())
    return plain[0], plain[1:]


def session_keys(secret, client_nonce, server_nonce):
    salt = client_nonce + server_nonce
    return (AESGCM(hkdf_sha256(secret, salt, b"kfd-dli v1 c2s", 32)),
            AESGCM(hkdf_sha256(secret, salt, b"kfd-dli v1 s2c", 32)))


class WsClosed(Exception):
    def __init__(self, code=1000):
        super().__init__(code)
        self.code = code


class WebSocket:
    """The server end of one RFC 6455 connection: whole binary messages in and out"""

    def __init__(self, rfile, wfile):
        self.rfile, self.wfile = rfile, wfile

    def _read(self, n):
        b = self.rfile.read(n)
        if b is None or len(b) != n:
            raise WsClosed(1006)
        return b

    def send(self, payload, opcode=0x2):
        n = len(payload)
        head = bytes([0x80 | opcode])
        if n < 126:
            head += bytes([n])
        elif n < 65536:
            head += bytes([126]) + struct.pack(">H", n)
        else:
            head += bytes([127]) + struct.pack(">Q", n)
        self.wfile.write(head + bytes(payload))
        self.wfile.flush()

    def close(self, code):
        try:
            self.send(struct.pack(">H", code), 0x8)
        except OSError:
            pass

    def recv(self):
        """The next whole binary message; WsClosed when the peer closes or breaks the framing"""
        msg, kind = bytearray(), None
        while True:
            b0, b1 = self._read(2)
            fin, op = b0 & 0x80, b0 & 0x0F
            if b0 & 0x70 or not b1 & 0x80:
                raise WsClosed(1002)            # reserved bits, or a client frame without its mask
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            if op >= 0x8 and (n > 125 or not fin):
                raise WsClosed(1002)
            if n > WS_MAX_MESSAGE or len(msg) + n > WS_MAX_MESSAGE:
                raise WsClosed(1009)
            mask = self._read(4)
            data = bytes(c ^ mask[i % 4] for i, c in enumerate(self._read(n)))
            if op == 0x8:
                raise WsClosed(1000)
            if op == 0x9:
                self.send(data, 0xA)
                continue
            if op == 0xA:
                continue
            if op == 0x1:
                raise WsClosed(1003)            # text: the protocol is binary only
            if op == 0x2:
                if kind is not None:
                    raise WsClosed(1002)
                kind = op
            elif op != 0x0 or kind is None:
                raise WsClosed(1002)
            msg += data
            if fin:
                return bytes(msg)


class HelperSession:
    """One kfd-dli.v1 session over a WebSocket (handshake, CONFIRM, READY, then TXRX to the Target)"""

    def __init__(self, ws, secret, target, timeout_ms=2000):
        self.ws, self.secret, self.target, self.timeout_ms = ws, secret, target, timeout_ms
        self.tx = self.rx = 0

    def _send(self, rtype, body):
        self.ws.send(seal_record(self.s2c, self.tx, rtype, body))
        self.tx += 1

    def _open(self, rec):
        t, body = open_record(self.c2s, self.rx, rec)
        self.rx += 1
        return t, body

    def run(self):
        hello = self.ws.recv()
        if len(hello) != 17 or hello[0] != HELLO_C:
            raise WsClosed(1002)
        server_nonce = secrets.token_bytes(16)
        self.c2s, self.s2c = session_keys(self.secret, hello[1:], server_nonce)
        self.ws.send(bytes([HELLO_S]) + server_nonce)
        try:
            t, body = self._open(self.ws.recv())
        except AuthError:
            raise WsClosed(1002)                # the wrong secret: the page reports wrong-secret
        if t != REC_CONFIRM:
            raise WsClosed(1002)
        host = "127.0.0.1"
        if body:
            try:
                asked = json.loads(body.decode("utf-8")).get("radioHost")
            except (ValueError, AttributeError):
                raise WsClosed(1002)
            if not allowed_radio_address(asked):
                raise WsClosed(1002)            # the page reports radio-address-refused
            host = asked
        self._send(REC_READY, json.dumps({"helperVersion": HELPER_VERSION, "radioHost": host, "radioPort": PORT,
                                          "timeoutMs": self.timeout_ms}).encode())
        print("web keyloader connected")
        while True:
            try:
                t, body = self._open(self.ws.recv())
            except AuthError:
                raise WsClosed(1002)
            if t != REC_TXRX or not body:
                raise WsClosed(1002)
            if len(body) > MAX_DATAGRAM:
                self._send(REC_ERROR, bytes([ERR_TOO_LARGE]))
                continue
            try:
                r = self.target.datagram(body, "web keyloader")
            except (AreaError, OSError) as e:
                print(f"p25_keyload: {e}", file=sys.stderr)
                self._send(REC_ERROR, bytes([ERR_FATAL]))
                raise WsClosed(1011)
            if r:
                self._send(REC_REPLY, r)
            else:
                self._send(REC_ERROR, bytes([ERR_TIMEOUT]))


class _HelperHTTP(http.server.ThreadingHTTPServer):
    daemon_threads = True


class _HelperHandler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "p25_keyload"
    sys_version = ""

    def log_message(self, *a):          # quiet: request lines are noise, and errors are reported where they happen
        pass

    def _plain(self, code, extra=()):
        self.send_response(code)
        for k, v in extra:
            self.send_header(k, v)
        self.send_header("Content-Length", "0")
        self.send_header("Connection", "close")
        self.end_headers()
        self.close_connection = True

    def _origin_ok(self):
        """The request's Origin when the page is allowed (or "" with --allow-no-origin); None to refuse"""
        h = self.server.helper
        if self.headers.get("Host") != f"127.0.0.1:{h.port}":
            return None
        origin = self.headers.get("Origin")
        if origin is None:
            return "" if h.allow_no_origin else None
        return origin if origin in h.origins else None

    def _cors(self, origin):
        out = [("Vary", "Origin")]
        if origin:
            out.append(("Access-Control-Allow-Origin", origin))
        # Chrome's Private Network Access preflight and its Local Network Access successor
        if self.headers.get("Access-Control-Request-Private-Network") == "true":
            out.append(("Access-Control-Allow-Private-Network", "true"))
        if self.headers.get("Access-Control-Request-Local-Network") == "true":
            out.append(("Access-Control-Allow-Local-Network", "true"))
        return out

    def do_OPTIONS(self):
        origin = self._origin_ok()
        if origin is None or self.path != "/pairing":
            self._plain(403)
            return
        self._plain(204, self._cors(origin) + [("Access-Control-Allow-Methods", "GET"),
                                               ("Access-Control-Max-Age", "600")]
                    + ([("Access-Control-Allow-Headers", self.headers["Access-Control-Request-Headers"])]
                       if self.headers.get("Access-Control-Request-Headers") else []))

    def do_GET(self):
        origin = self._origin_ok()
        if origin is None:
            self._plain(403)
            return
        if self.path == "/pairing":
            body = json.dumps({"pairing": self.server.helper.pairing}).encode()
            self.send_response(200)
            for k, v in self._cors(origin) + [("Content-Type", "application/json"), ("Cache-Control", "no-store"),
                                              ("Content-Length", str(len(body))), ("Connection", "close")]:
                self.send_header(k, v)
            self.end_headers()
            self.wfile.write(body)
            self.close_connection = True
            return
        if self.path != "/dli":
            self._plain(404)
            return
        self._websocket()

    def _websocket(self):
        h = self.server.helper
        protos = [p.strip() for p in self.headers.get("Sec-WebSocket-Protocol", "").split(",")]
        key = self.headers.get("Sec-WebSocket-Key")
        if (self.headers.get("Upgrade", "").lower() != "websocket" or not key
                or "upgrade" not in self.headers.get("Connection", "").lower()
                or self.headers.get("Sec-WebSocket-Version") != "13" or SUBPROTOCOL not in protos):
            self._plain(400)
            return
        if not h.busy.acquire(blocking=False):
            self._plain(503)
            return
        try:
            accept = base64.b64encode(hashlib.sha1(key.encode() + WS_GUID).digest()).decode()
            self.send_response(101, "Switching Protocols")
            self.send_header("Upgrade", "websocket")
            self.send_header("Connection", "Upgrade")
            self.send_header("Sec-WebSocket-Accept", accept)
            self.send_header("Sec-WebSocket-Protocol", SUBPROTOCOL)
            self.end_headers()
            self.wfile.flush()
            self.close_connection = True
            self.connection.settimeout(SESSION_IDLE_S)
            ws = WebSocket(self.rfile, self.wfile)
            try:
                HelperSession(ws, h.secret, h.target).run()
            except WsClosed as e:
                if e.code != 1006:
                    ws.close(e.code)
                if e.code not in (1000, 1006):
                    print(f"web keyloader session ended (close code {e.code})")
            except (OSError, socket.timeout):
                pass
        finally:
            h.busy.release()
            print("web keyloader disconnected")


class Helper:
    """The kfd-dli.v1 helper: GET /pairing and the /dli WebSocket on 127.0.0.1"""

    def __init__(self, target, origins, port=None, allow_no_origin=False):
        self.target, self.origins, self.allow_no_origin = target, set(origins), allow_no_origin
        self.secret = secrets.token_bytes(32)
        self.busy = threading.Lock()
        self.httpd = None
        for p in ([port] if port is not None else HELPER_PORTS):
            try:
                self.httpd = _HelperHTTP(("127.0.0.1", p), _HelperHandler)
                break
            except OSError:
                continue
        if self.httpd is None:
            raise OSError("none of the helper ports is free: " + ", ".join(map(str, HELPER_PORTS)))
        self.httpd.helper = self
        self.port = self.httpd.server_address[1]
        self.pairing = f"dli={self.port}." + base64.urlsafe_b64encode(self.secret).rstrip(b"=").decode()


def serve_helper(args):
    t = Target(args.codeplug, args.output or args.codeplug, args.rsi)
    h = Helper(t, args.origin, args.helper_port, args.allow_no_origin)
    print(f"web keyloader helper on 127.0.0.1:{h.port} for {', '.join(sorted(h.origins))}, writing keys to {t.out}")
    print("The keyloader page finds this helper by itself. If it doesn't, add this to the page's address:")
    print(f"  #{h.pairing}")
    print("Ctrl-C ends")
    list_keys(t.rx.store)
    try:
        h.httpd.serve_forever()
    except KeyboardInterrupt:
        print()
        list_keys(t.rx.store)
    finally:
        h.httpd.server_close()


# ---- self-test ----

def _kmm(msg_id, body, mfid=MFID_90):
    pre = bytes([0, mfid, ALGID_CLEAR]) + b"\0" * 11
    return pre + bytes([msg_id]) + struct.pack(">H", len(body) + 7) + bytes([0x80]) + b"\xff\xff\xff" + \
        b"\x00\x00\x01" + bytes(body)


def _modify(keyset, alg, items):
    klen = len(items[0][3]) if items else 0
    b = bytes([0, 0, ALGID_CLEAR, 0, 0, keyset, alg, klen, len(items)])
    for fmt, sln, kid, key in items:
        b += bytes([fmt]) + struct.pack(">HH", sln, kid) + key
    return _kmm(MODIFY_KEY, b)


def self_test():
    import cps_client     # the radio-side validity check, next to this script

    def body(r):
        return r[PREAMBLE + KMM_HDR:]

    img = bytearray(b"\xff" * 0x10000)
    area = Area(img[AREA:AREA + SECTOR])
    # another tool's key and a system 0 already there: kept, and the key system takes the next number
    area.set(0x0001, b"\x05")
    area.set(KEY_SYSTEM + 0, bytes([1]) + bytes(27))
    rx = Receiver(KeyStore(area), 0x123456)

    r = rx.handle(_kmm(SESSION, bytes([1, 0x01, 1, 1, 1])))
    assert body(r) == bytes([1, 0x02, 2, 1, 1]), body(r).hex()
    assert r[1] == MFID_90 and r[PREAMBLE + 7:PREAMBLE + 10] == b"\x12\x34\x56"
    assert body(rx.handle(_kmm(SESSION, bytes([0, 0x01, 1]), MFID_STD))) == bytes([0, 0x02, 2])
    assert body(rx.handle(_kmm(INV_CMD, bytes([INV_ACTIVE_KSET])))) == bytes([2, 0, 1, 1])

    tek, kek = bytes(range(32)), bytes(range(32, 64))
    r = rx.handle(_modify(1, 0x84, [(0x00, 1, 0x1234, tek), (0x00, 2, 0x0042, tek)]))
    assert body(r) == bytes([MODIFY_KEY, 2, 0x84, 0x12, 0x34, 0, 0x84, 0x00, 0x42, 0]), body(r).hex()
    assert rx.changed
    r = rx.handle(_modify(KEYSET_KEK, 0x84, [(0x80, 0xF001, 0x0001, kek)]))
    assert body(r)[-1] == ST_OK
    st = KeyStore(area)
    assert st.system() == (1, 2), st.system()
    sysrec = area.get(KEY_SYSTEM + 1)
    assert sysrec[0] == SYSTYPE_P25 and sysrec[1] == SYS_TX and sysrec[3] == 0 and sysrec[12:20] == SYSTEM_NAME
    assert name_check(b"A".ljust(16, b"\0")) == 0x18A9 and name_check(b"\0" * 16) == 0x706C
    keys = st.keys()
    assert [s for s, _ in keys] == [0, 1, 2]
    assert keys[0][1] == bytes([1, 0x84, 0x34, 0x12, 0, 1, 1, 0]) + tek
    assert keys[2][1][:8] == bytes([1, 0x84, 1, 0, FLAG_KEK, 0xFF, 0x01, 0xF0])

    # a reload at the same keyset and SLN replaces in place
    rx.handle(_modify(1, 0x84, [(0x00, 1, 0x5555, kek)]))
    keys = st.keys()
    assert len(keys) == 3 and keys[0][1][2:4] == b"\x55\x55" and keys[0][1][8:] == kek

    r = rx.handle(_kmm(INV_CMD, bytes([INV_ACTIVE_KEYS, 0, 0, 0, 0, 2])))
    assert body(r)[:6] == bytes([INV_ACTIVE_KEYS, 0, 0, 2, 0, 2]), body(r).hex()
    assert body(r)[6:12] == bytes([1, 0, 1, 0x84, 0x55, 0x55])
    r = rx.handle(_kmm(INV_CMD, bytes([INV_ACTIVE_KEYS, 0, 0, 2, 0, 2])))
    assert body(r)[:6] == bytes([INV_ACTIVE_KEYS, 0, 0, 0, 0, 1])
    assert body(rx.handle(_kmm(INV_CMD, bytes([INV_KSET_TAGGING])))) == bytes([0xF9, 0, 2, 0, 1, 0, 0x80, 0xFF, 0])
    assert body(rx.handle(_kmm(INV_CMD, bytes([INV_RSI_ITEMS])))) == bytes([0x0B, 0, 1, 0x12, 0x34, 0x56, 0, 0])

    # refusals: wrong length, clear ALGID, encrypted load, unknown erase, unknown message, MFID
    assert body(rx.handle(_modify(1, 0x84, [(0, 9, 9, b"\1" * 8)])))[-1] == ST_NOT_DONE
    assert body(rx.handle(_modify(1, 0x80, [(0, 9, 9, b"\1" * 8)])))[-1] == ST_BAD_ALG_ID
    enc = bytearray(_modify(1, 0x84, [(0, 9, 9, tek)]))
    enc[PREAMBLE + KMM_HDR + 2] = 0x84
    assert body(rx.handle(bytes(enc))) == bytes([MODIFY_KEY, 0, 0, ST_NO_DECRYPT])
    assert body(rx.handle(_modify(1, 0x84, [(0x20, 0x77, 0, tek)])))[-1] == ST_NO_ITEM
    assert body(rx.handle(_kmm(0x55, b""))) == bytes([0x55, 0, 0, ST_BAD_MSG_ID])
    assert body(rx.handle(_kmm(SESSION, bytes([1, 1, 1]), 0x42)))[-1] == ST_BAD_MFID
    assert rx.handle(b"\1" + bytes(30)) is None
    assert len(st.keys()) == 3
    assert not any(tek[:8] in line.encode() or kek[:8] in line.encode() for line in rx.log)

    # erase, then the image round trip: a valid area the radio reads, other keys kept
    assert body(rx.handle(_modify(1, 0x84, [(0x20, 2, 0, tek)])))[-1] == ST_OK
    assert [s for s, _ in st.keys()] == [0, 2]
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "cp.bin")
        save_image(p, img, area)
        img2 = load_image(p)
        assert img2[:AREA] == img[:AREA] and img2[AREA + SECTOR:] == img[AREA + SECTOR:]
        assert cps_client.area_state(img2[AREA:AREA + SECTOR]) == "valid"
        a2 = Area(img2[AREA:AREA + SECTOR])
        assert a2.get(0x0001) == b"\x05" and a2.entries == area.entries
    rx.handle(_kmm(ZEROIZE_CMD, b""))
    assert st.keys() == [] and st.system()[0] == 1

    newer = bytearray(b"\xff" * SECTOR)
    newer[:5] = KV_MAGIC + b"\x02"
    try:
        Area(newer)
        raise AssertionError("a newer area was taken")
    except AreaError:
        pass
    _self_test_crypto()
    _self_test_helper()
    print("p25_keyload self-test passed")


def _self_test_crypto():
    h = bytes.fromhex
    # FIPS-197 C.3
    assert AES256(bytes(range(32))).encrypt(h("00112233445566778899aabbccddeeff")) == \
        h("8ea2b7ca516745bfeafc49904b496089")
    # GCM test cases 13, 14 and 16 (AES-256)
    g = AESGCM(bytes(32))
    assert g.encrypt(bytes(12), b"", b"") == h("530f8afbc74536b9a963b4f1c4cb738b")
    assert g.encrypt(bytes(12), bytes(16), b"") == h("cea7403d4d606b6e074ec5d3baf39d18d0d1c8a799996bf0265b98b5d48ab919")
    g = AESGCM(h("feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308"))
    nonce, aad = h("cafebabefacedbaddecaf888"), h("feedfacedeadbeeffeedfacedeadbeefabaddad2")
    plain = h("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a72"
              "1c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39")
    sealed = h("522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa"
               "8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662"
               "76fc6ece0f4e1768cddf8853bb2d551b")
    assert g.encrypt(nonce, plain, aad) == sealed
    assert g.decrypt(nonce, sealed, aad) == plain
    for bad in (sealed[:-1] + bytes([sealed[-1] ^ 1]), bytes([sealed[0] ^ 1]) + sealed[1:]):
        try:
            g.decrypt(nonce, bad, aad)
            raise AssertionError("a forged message opened")
        except AuthError:
            pass
    # RFC 5869 A.1
    assert hkdf_sha256(b"\x0b" * 22, bytes(range(13)), bytes(range(0xF0, 0xFA)), 42) == \
        h("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865")
    # records: only the exact counter and AAD open them
    k = AESGCM(bytes(range(32)))
    rec = seal_record(k, 5, REC_TXRX, b"abc")
    assert rec[0] == REC_OUTER and len(rec) == 1 + 1 + 3 + 16 and open_record(k, 5, rec) == (REC_TXRX, b"abc")
    for c in (4, 6, COUNTER_MAX):
        try:
            open_record(k, c, rec)
            raise AssertionError("a record opened at the wrong counter")
        except AuthError:
            pass
    other = bytes([REC_OUTER]) + k.encrypt(_nonce(5), bytes([REC_TXRX]) + b"abc", b"kfd-dli.v0")
    try:
        open_record(k, 5, other)
        raise AssertionError("a record opened with the wrong AAD")
    except AuthError:
        pass
    assert allowed_radio_address("192.168.1.20") and allowed_radio_address("127.0.0.1")
    assert not any(allowed_radio_address(a) for a in ("8.8.8.8", "192.168.01.1", "localhost", "0.0.0.0", "::1"))


class _WsClient:
    """A minimal kfd-dli.v1 page for the self-test"""

    def __init__(self, port, origin, protocol=SUBPROTOCOL):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=10)
        key = base64.b64encode(secrets.token_bytes(16)).decode()
        self.s.sendall((f"GET /dli HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n"
                        f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n"
                        f"Sec-WebSocket-Protocol: {protocol}\r\nOrigin: {origin}\r\n\r\n").encode())
        self.f = self.s.makefile("rb")
        self.status = int(self.f.readline().split()[1])
        while self.f.readline() not in (b"\r\n", b""):
            pass

    def send(self, data, opcode=0x2):
        mask = secrets.token_bytes(4)
        n = len(data)
        head = bytes([0x80 | opcode]) + (bytes([0x80 | n]) if n < 126 else bytes([0x80 | 126]) + struct.pack(">H", n))
        self.s.sendall(head + mask + bytes(c ^ mask[i % 4] for i, c in enumerate(data)))

    def recv(self):
        """(opcode, payload)"""
        b0, b1 = self.f.read(2)
        n = b1 & 0x7F
        if n == 126:
            n = struct.unpack(">H", self.f.read(2))[0]
        return b0 & 0x0F, self.f.read(n)

    def close(self):
        self.s.close()


def _http(port, method, path, headers):
    s = socket.create_connection(("127.0.0.1", port), timeout=10)
    s.sendall((f"{method} {path} HTTP/1.1\r\n" + "".join(f"{k}: {v}\r\n" for k, v in headers.items()) +
               "\r\n").encode())
    data = b""
    while True:
        b = s.recv(4096)
        if not b:
            break
        data += b
    s.close()
    head, _, body = data.partition(b"\r\n\r\n")
    lines = head.decode().split("\r\n")
    return int(lines[0].split()[1]), dict(line.split(": ", 1) for line in lines[1:]), body


def _self_test_helper():
    origin = "https://portal.example"
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "cp.bin")
        with open(p, "wb") as f:
            f.write(b"\xff" * 0x10000)
        t = Target(p, p, 0xFFFFFF)
        hp = Helper(t, [origin], port=0)
        th = threading.Thread(target=hp.httpd.serve_forever, daemon=True)
        th.start()
        port = hp.port
        quiet = open(os.devnull, "w")
        old, sys.stdout = sys.stdout, quiet
        try:
            host = {"Host": f"127.0.0.1:{port}"}
            st, hd, body = _http(port, "GET", "/pairing", {**host, "Origin": origin})
            assert st == 200 and hd["Access-Control-Allow-Origin"] == origin
            pairing = json.loads(body)["pairing"]
            assert pairing == hp.pairing and re.fullmatch(r"dli=[0-9]+\.[A-Za-z0-9_-]{43}", pairing)
            assert _http(port, "GET", "/pairing", {**host, "Origin": "https://evil.example"})[0] == 403
            assert _http(port, "GET", "/pairing", {"Host": f"localhost:{port}", "Origin": origin})[0] == 403
            assert _http(port, "GET", "/pairing", host)[0] == 403
            st, hd, _ = _http(port, "OPTIONS", "/pairing", {**host, "Origin": origin,
                                                            "Access-Control-Request-Method": "GET",
                                                            "Access-Control-Request-Private-Network": "true"})
            assert st == 204 and hd["Access-Control-Allow-Private-Network"] == "true"
            assert _WsClient(port, "https://evil.example").status == 403
            assert _WsClient(port, origin, "other").status == 400

            # the wrong secret: CONFIRM doesn't open, the helper closes with 1002
            c = _WsClient(port, origin)
            assert c.status == 101
            cn = secrets.token_bytes(16)
            c.send(bytes([HELLO_C]) + cn)
            op, sh = c.recv()
            c2s, _ = session_keys(bytes(32), cn, sh[1:])
            c.send(seal_record(c2s, 0, REC_CONFIRM, b""))
            assert c.recv() == (0x8, struct.pack(">H", 1002))
            c.close()

            # a session: one at a time, a key loaded and saved
            c = _WsClient(port, origin)
            assert c.status == 101
            cn = secrets.token_bytes(16)
            c.send(bytes([HELLO_C]) + cn)
            op, sh = c.recv()
            assert op == 0x2 and len(sh) == 17 and sh[0] == HELLO_S
            c2s, s2c = session_keys(hp.secret, cn, sh[1:])
            c.send(seal_record(c2s, 0, REC_CONFIRM, json.dumps({"radioHost": "192.168.7.7"}).encode()))
            t_, ready = open_record(s2c, 0, c.recv()[1])
            info = json.loads(ready)
            assert t_ == REC_READY and info["radioHost"] == "192.168.7.7" and info["radioPort"] == PORT
            assert _WsClient(port, origin).status == 503
            c.send(seal_record(c2s, 1, REC_TXRX, _kmm(SESSION, bytes([1, 0x01, 1, 1, 1]))))
            t_, r = open_record(s2c, 1, c.recv()[1])
            assert t_ == REC_REPLY and r[PREAMBLE + KMM_HDR:] == bytes([1, 0x02, 2, 1, 1])
            c.send(seal_record(c2s, 2, REC_TXRX, _modify(1, 0x84, [(0, 1, 0x77, bytes(range(32)))])))
            t_, r = open_record(s2c, 2, c.recv()[1])
            assert t_ == REC_REPLY and r[PREAMBLE + KMM_HDR:] == bytes([MODIFY_KEY, 1, 0x84, 0, 0x77, 0])
            c.send(seal_record(c2s, 3, REC_TXRX, b"\1" + bytes(30)))      # no reply from the radio side
            assert open_record(s2c, 3, c.recv()[1]) == (REC_ERROR, bytes([ERR_TIMEOUT]))
            c.send(seal_record(c2s, 9, REC_TXRX, b"\0"))                   # out of order: the session ends
            assert c.recv() == (0x8, struct.pack(">H", 1002))
            c.close()
        finally:
            sys.stdout = old
            quiet.close()
            hp.httpd.shutdown()
            hp.httpd.server_close()
        keys = KeyStore(Area(load_image(p)[AREA:AREA + SECTOR])).keys()
        assert len(keys) == 1 and keys[0][1][:8] == bytes([0, 0x84, 0x77, 0, 0, 1, 1, 0])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    ap.add_argument("codeplug", nargs="?", help="the codeplug image to put keys in")
    ap.add_argument("-o", "--output", help="where to write the image (default: the input file)")
    ap.add_argument("--bind", default="0.0.0.0", help="address to listen on (default 0.0.0.0)")
    ap.add_argument("--port", type=int, default=PORT, help=f"UDP port (default {PORT})")
    ap.add_argument("--rsi", type=lambda s: int(s, 0), default=0xFFFFFF,
                    help="the RSI to answer with, the radio's P25 unit ID (default 0xFFFFFF)")
    ap.add_argument("--helper", action="store_true",
                    help="act as the web keyloader's local helper (kfd-dli.v1) instead of listening on UDP")
    ap.add_argument("--origin", action="append", default=[],
                    help="with --helper: the keyloader page's origin, e.g. https://portal.example (repeatable)")
    ap.add_argument("--helper-port", type=int, help="with --helper: this port, not the first free helper port")
    ap.add_argument("--allow-no-origin", action="store_true",
                    help="with --helper: also take requests without an Origin header (tests; a browser always "
                         "sends one)")
    ap.add_argument("--list", action="store_true", help="list the image's P25 keys (never their octets) and exit")
    ap.add_argument("--self-test", action="store_true", help="test the logic, no network")
    args = ap.parse_args()
    if args.self_test:
        self_test()
        return 0
    if not args.codeplug:
        ap.error("give a codeplug image")
    try:
        if args.list:
            list_keys(KeyStore(Area(load_image(args.codeplug)[AREA:AREA + SECTOR])))
            return 0
        sys.stdout.reconfigure(line_buffering=True)     # each load shows as it happens, piped or not
        if args.helper:
            if not args.origin:
                ap.error("--helper needs --origin, the keyloader page's origin")
            serve_helper(args)
        else:
            serve(args)
    except (AreaError, OSError) as e:
        print(f"p25_keyload: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    sys.exit(main())
