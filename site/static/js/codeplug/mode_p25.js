// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The P25 mode modules of the Codeplug Editor (docs/spec/p25-codeplug.md): kind 2 (conventional), kind 3 (trunked),
// system type 2 (the P25 key system, docs/spec/p25-keyload.md 4) and system type 3 on the channel-mode layer
// (channelmodes.js). Bytes to fields and back, and the fields the pages
// show, as data. Talk targets are the contact list's: a group contact is a talk group, a private one a unit.

import { u8, u16, u24, u32, s8, put16, put24, put32, grow, hex as hexBytes, unhex } from "./modebytes.js";

export const NAC_DEFAULT = 0x293, NAC_ANY = 0xF7E, NAC_REPEAT_ANY = 0xF7F, NAC_SET = 0x8000;
export const UNIT_MAX = 0xFFFFFE;
// Above this the editor warns: unit IDs this long are unusual (the standard's range is not checked here)
export const UNIT_WARN = 9999999;
export const WACN_ANY = 0xFFFFFF, SYSID_ANY = 0xFFFF, P25_UNKNOWN = 0xFF;
// Network IDs the radio never transmits on: WACN BEE00..BEEFF, system ID 00A. The firmware enforces it and these
// copies only let the editor show it; core/p25/p25.h (P25_WACN_NO_TX, P25_WACN_NO_TX_MASK, P25_SYSID_NO_TX) is the
// source, and a test compares the two.
export const WACN_NO_TX = 0xBEE00, WACN_NO_TX_MASK = 0xFFF00, SYSID_NO_TX = 0x00A;

const hex = (v, digits) => v.toString(16).toUpperCase().padStart(digits, "0");

// The editor's notice for a system the radio never transmits on, { key, params }, or null when it may: it names the ID
// that matched as it is in the fields, the WACN when that is in the blocked range, else the system ID
function noTxNote(f) {
	if (f.wacn != null && (f.wacn & WACN_NO_TX_MASK) === WACN_NO_TX) return { key: "editor.p25.no_tx_wacn", params: { id: hex(f.wacn, 5) } };
	if (f.sysid === SYSID_NO_TX) return { key: "editor.p25.no_tx_sysid", params: { id: hex(f.sysid, 3) } };
	return null;
}

// A NAC field: its value when set, else dflt; a value the field can't hold reads as dflt too
const nacField = (f, dflt) => ((f & NAC_SET) && !(f & 0x7000) ? f & 0x0FFF : dflt);
const nacOut = (v, dflt) => (v === dflt ? 0 : NAC_SET | (v & 0x0FFF));

// A talk group is 16 bits: a group contact above that calls talk group 1 (2)
function tgRange(c, problem) {
	const tg = c.contact && typeof c.contact === "object" ? c.contact : null;
	if (tg && tg.type === "group" && tg.id > 0xFFFF) problem.warn("contact", "p25_tg_range");
}

// --- Keys (p25-keyload.md 4) ---

export const P25_KEY_SYSTEM = 2, ALGID_CLEAR = 0x80, ALGID_AES256 = 0x84;
export const KEY_FLAG_KEK = 0x10;
// The keyset and SLN ranges of keys typed in the editor (KFDtool's keep what it loaded): TEKs 1-4095, KEKs F000-FFFF
export const EDITOR_KEYSET = 1, TEK_SLN = [1, 4095], KEK_SLN = [0xF000, 0xFFFF];
const KEY_REC_HDR = 8;
// The algorithms a loaded key may carry: name and key length. The radio encrypts and decrypts AES-256 only; the editor
// offers only that for a new key
const ALGS = { 0x81: ["DES-OFB", 8], 0x83: ["TDEA", 24], 0x84: ["AES-256", 32], 0x89: ["AES-128", 16], 0xAA: ["ADP", 5] };

export const algName = (alg) => ALGS[alg]?.[0] ?? `ALGID ${hex(alg, 2)}`;
// A key's length in octets: its algorithm's, else the length it was read with
export const keyLen = (k) => ALGS[k.alg ?? ALGID_AES256]?.[1] ?? (k.key ? k.key.length / 2 : 32);
export const randomKey = (n, rng = globalThis.crypto) => hexBytes(rng.getRandomValues(new Uint8Array(n)));

// A channel's key, as its params hold it: ALGID and key ID in one number, null for clear
// An ALGID a channel may name: not clear, and not 00 or FF
const keyAlg = (alg) => alg !== ALGID_CLEAR && alg !== 0 && alg !== 0xFF;
export const channelKey = (alg, id) => ((alg & 0xFF) << 16) | (id & 0xFFFF);
export const keyText = (k) => `${hex(k & 0xFFFF, 4)} · ${algName(k >>> 16)}`;

// The keys a channel on system s may transmit with: its TEKs (KEKs only wrap keys), as channel keys, sorted
export function channelKeys(s) {
	if (!s || typeof s !== "object") return [];
	const ks = (s.trafficKeys ?? []).filter((k) => !k.kek && Number.isInteger(k.id)).map((k) => channelKey(k.alg ?? ALGID_AES256, k.id));
	return [...new Set(ks)].sort((a, b) => a - b);
}

// Keys given an SLN where they need one: a new key (none yet) and a key whose KEK box changed since it was read take
// the lowest SLN no other key holds, in their range; every other key keeps what it has
export function assignSlns(keys) {
	const needs = (k) => k.sln == null || (k.kekRead != null && !!k.kek !== k.kekRead);
	const used = new Set(keys.filter((k) => !needs(k)).map((k) => k.sln));
	return keys.map((k) => {
		if (!needs(k)) return k;
		const [lo, hi] = k.kek ? KEK_SLN : TEK_SLN;
		let sln = lo;
		while (sln <= hi && used.has(sln)) sln++;
		if (sln > hi) throw new Error("No free P25 SLN");
		used.add(sln);
		return { ...k, alg: k.alg ?? ALGID_AES256, keyset: k.keyset ?? EDITOR_KEYSET, sln, kek: !!k.kek, kekRead: !!k.kek };
	});
}

// --- Conventional channel (2) ---

export function decodeConv(b) {
	const sq = u8(b, 0) & 3;
	let rx = nacField(u16(b, 1), NAC_DEFAULT);
	if (rx === NAC_REPEAT_ANY) rx = NAC_DEFAULT;
	const txDflt = rx === NAC_ANY ? NAC_DEFAULT : rx;
	let tx = nacField(u16(b, 3), txDflt);
	if (tx === NAC_ANY || tx === NAC_REPEAT_ANY) tx = txDflt;
	const out = { squelch: sq === 1 ? 1 : 0, rxNac: rx, txNac: tx };
	// the key (offset 5 ALGID, 6 key ID), only when there is one: a block too short to hold it is clear, and so are
	// ALGIDs 00 and FF (an erased or zeroed block)
	if (b && b.length >= 8 && keyAlg(b[5])) out.key = channelKey(b[5], u16(b, 6));
	return out;
}

export function encodeConv(p, prev = null) {
	const keyed = p.key != null && keyAlg(p.key >>> 16);
	const v = grow(prev, 8);
	v[0] = (v[0] & ~3) | (p.squelch === 1 ? 1 : 0);
	put16(v, 1, nacOut(p.rxNac, NAC_DEFAULT));
	put16(v, 3, nacOut(p.txNac, p.rxNac === NAC_ANY ? NAC_DEFAULT : p.rxNac));
	v[5] = keyed ? p.key >>> 16 : ALGID_CLEAR;
	put16(v, 6, keyed ? p.key & 0xFFFF : 0);
	return v;
}

// The radio-wide record (1): {unitId: 0 = the radio's DMR ID}
export function decodeUnit(b) {
	const id = b && b.length >= 4 ? u32(b, 0) : 0;
	return { unitId: id >= 1 && id <= UNIT_MAX ? id : 0 };
}

const nacText = (v) => v.toString(16).toUpperCase().padStart(3, "0");
const nacFieldDef = (key, label) => ({ key, label, type: "hex", min: 0, max: 0xFFF, digits: 3, format: nacText });

export const p25Kind = {
	id: 2,
	feature: "P25",
	// the P25 key system, where the channel's key is: none for a clear channel
	systemType: P25_KEY_SYSTEM,
	optionalSystem: true,
	contacts: true,
	ownFreqs: true,
	defaultTx: true,
	recordFields: ["contact", "rxList", "dmrId", "dmo"],
	flags: {},
	// in the params only when set: the key the channel uses
	optionalParams: ["key"],
	newParams: () => ({ squelch: 0, rxNac: NAC_DEFAULT, txNac: NAC_DEFAULT }),
	decode: decodeConv,
	encode: encodeConv,
	fields: () => [
		{ key: "squelch", label: "editor.p25.squelch", type: "select", options: () => [[0, "editor.p25.squelch0"], [1, "editor.p25.squelch1"]] },
		// blank: the default NAC; the TX NAC's, the RX NAC
		{ ...nacFieldDef("rxNac", "editor.p25.rx_nac"), blank: NAC_DEFAULT, help: "editor.p25.nac_any" },
		{ ...nacFieldDef("txNac", "editor.p25.tx_nac"), blank: (p) => (p.rxNac === NAC_ANY ? NAC_DEFAULT : p.rxNac) },
		// the keys are the TEKs of the system picked in the same form: the list follows it (dynamic). A key the system
		// lacks stays listed, and validate warns
		{ key: "key", label: "editor.p25.encryption", type: "select", dynamic: true, help: "editor.p25.encryption_help", options: (r) => {
			const keys = channelKeys(r?.system), cur = r?.params?.key;
			if (cur != null && !keys.includes(cur)) keys.push(cur);
			return [[null, "editor.p25.clear"], ...keys.map((k) => [k, keyText(k)])];
		} },
	],
	// a key picked: the channel transmits encrypted
	encryptsTx: (c, p) => p?.key != null,
	validate(c, p, problem) {
		tgRange(c, problem);
		if (p.rxNac === NAC_REPEAT_ANY) problem.err("rxNac", "p25_nac_repeat");
		if (p.txNac === NAC_ANY || p.txNac === NAC_REPEAT_ANY) problem.err("txNac", "p25_nac_any_tx");
		// the radio refuses to transmit without the key
		if (p.key != null && !channelKeys(c.system).includes(p.key)) problem.warn("system", "p25_missing_key");
	},
	settings: {
		key: "p25",
		decode: decodeUnit,
		encode: (s, prev) => {
			if (!s.unitId) return null;
			const v = grow(prev, 4);
			put32(v, 0, s.unitId);
			return v;
		},
		fields: [{ key: "unitId", label: "editor.p25.unit_id", type: "int", min: 0, max: UNIT_MAX, blank: 0, help: "editor.p25.unit_id_help" }],
		validate(s, problem) {
			if (s.unitId > UNIT_WARN) problem.warn("unitId", "p25_unit_long", { max: UNIT_WARN });
		},
	},
};

// --- The P25 key system (2) ---

// No identity and no entries: the radio's P25 keys, typed here or loaded with KFDtool (p25-keyload.md). A key the
// editor doesn't change keeps its bytes: every field of the record is read and written back
export const p25KeySystem = {
	id: P25_KEY_SYSTEM,
	label: "editor.p25.key_system",
	feature: "P25_KEYLOAD",
	idLen: 0,
	conventional: true,
	defaultTx: true,
	sharingHelp: "editor.p25.keys_sharing_help",
	classes: [],
	newFields: () => ({}),
	decode: () => ({}),
	encode: (_, prev) => grow(prev, 0),
	fields: () => [],
	identity: () => "",
	ownedKeys: () => [],
	validate() {},
	// Record: system, ALGID, key ID (u16), flags (bit 4 KEK), keyset, SLN (u16), the key
	traffic: {
		max: 256,
		labels: { title: "editor.p25.keys", add: "editor.p25.add_key", show: "editor.p25.show_keys" },
		columns: [
			{ key: "id", label: "editor.p25.key_id", type: "hex", min: 0, max: 0xFFFF, digits: 4, format: (v) => hex(v, 4) },
			{ key: "alg", label: "editor.p25.algorithm", fixed: true, format: (k) => algName(k.alg ?? ALGID_AES256) },
			{ key: "kek", label: "editor.p25.kek", type: "bool" },
			{ key: "key", label: "editor.p25.key", type: "hexbytes", bytes: (k) => keyLen(k), secret: true, generate: (k) => randomKey(keyLen(k)) },
		],
		// two keys of one ID: allowed in other keysets, of other algorithms, or one a KEK
		unique: (k) => `${k.keyset ?? EDITOR_KEYSET}:${k.alg ?? ALGID_AES256}:${k.kek ? 1 : 0}:${k.id}`,
		complete: assignSlns,
		decode(v) {
			if (v.length <= KEY_REC_HDR || v[1] === ALGID_CLEAR) return null;
			const kek = (v[4] & KEY_FLAG_KEK) !== 0;
			return { id: u16(v, 2), alg: v[1], kek, kekRead: kek, flags: v[4], keyset: v[5], sln: u16(v, 6), key: hexBytes(v.subarray(KEY_REC_HDR)) };
		},
		encode(system, { id, alg = ALGID_AES256, kek = false, flags = 0, keyset = EDITOR_KEYSET, sln, key }) {
			const bytes = unhex(key);
			if (!bytes?.length || bytes.length !== keyLen({ alg, key }) || !Number.isInteger(id) || id < 0 || id > 0xFFFF ||
				!Number.isInteger(sln) || sln < 0 || sln > 0xFFFF)
				throw new Error("Invalid P25 key");
			const v = new Uint8Array(KEY_REC_HDR + bytes.length);
			v.set([system, alg, 0, 0, (flags & ~KEY_FLAG_KEK) | (kek ? KEY_FLAG_KEK : 0), keyset]);
			put16(v, 2, id);
			put16(v, 6, sln);
			v.set(bytes, KEY_REC_HDR);
			return v;
		},
	},
};

// --- Trunked system (3) ---

export function decodeTsys(b) {
	const w = b && b.length >= 3 ? u24(b, 0) : 0;
	const s = u16(b, 3);
	return {
		wacn: w === WACN_ANY ? null : w & 0xFFFFF,
		sysid: s === SYSID_ANY ? null : s & 0x0FFF,
		ccNac: (() => {
			const n = nacField(u16(b, 5), NAC_ANY);
			return n === NAC_ANY ? null : n;
		})(),
		skipEnc: (u8(b, 7) & 1) !== 0,
		planOnly: (u8(b, 7) & 2) !== 0,
		noReg: (u8(b, 7) & 4) !== 0,
		holdS: u8(b, 8),
		roamDbm: s8(b, 9),
	};
}

export function encodeTsys(s, prev = null) {
	const v = grow(prev, 10);
	put24(v, 0, s.wacn == null ? WACN_ANY : s.wacn & 0xFFFFF);
	put16(v, 3, s.sysid == null ? SYSID_ANY : s.sysid & 0x0FFF);
	put16(v, 5, s.ccNac == null ? 0 : NAC_SET | (s.ccNac & 0x0FFF));
	v[7] = (v[7] & ~7) | (s.skipEnc ? 1 : 0) | (s.planOnly ? 2 : 0) | (s.noReg ? 4 : 0);
	v[8] = s.holdS & 0xFF;
	v[9] = s.roamDbm & 0xFF;
	return v;
}

const optHex = (key, label, max, digits) => ({ key, label, type: "hex", min: 0, max, digits, any: true, format: (v) => hex(v, digits) });
const byteOrUnknown = (key, label) => ({ key, label, type: "int", min: 0, max: 254, any: true });

// The recommended ham system (docs/spec/ham-trunking.md 3): WACN 0x32350 (HAM in the Radix-50 code, shifted as WACN
// names are), any system ID, control channel NAC 0x293, encrypted calls skipped
export const HAM_P25 = { wacn: 0x32350, ccNac: 0x293 };

export const p25System = {
	id: 3,
	feature: "P25_TRUNK",
	idLen: 5,
	defaultTx: false,	// a new system is listen only until the user turns transmit on
	ham: {
		name: "Ham P25",
		tx: true,
		fields: () => ({ wacn: HAM_P25.wacn, sysid: null, ccNac: HAM_P25.ccNac, skipEnc: true, planOnly: false, noReg: false, holdS: 0, roamDbm: 0 }),
		asks: [],
		entries: (a) => [{ cls: 0, group: 0, flags: 0, control: true, iden: 0, chanNo: 0, rxHz: a.rxHz, txHz: a.txHz, raw: null }],
	},
	newFields: () => ({ wacn: null, sysid: null, ccNac: null, skipEnc: false, planOnly: false, noReg: false, holdS: 0, roamDbm: 0 }),
	decode: decodeTsys,
	encode: encodeTsys,
	identity: (s) => `WACN ${s.wacn == null ? "*" : s.wacn.toString(16).toUpperCase()} · SYS ${s.sysid == null ? "*" : s.sysid.toString(16).toUpperCase()}`,
	sections: [
		{ id: "identity", intro: "editor.p25.intro.identity" },
		{ id: "radio" },
		{ id: "calls" },
		{ id: "fallback" },
		{ id: "roaming", advanced: true },
		{ id: "sharing" },
	],
	// the fallback channel is stored, not used yet (p25-trunking.md)
	fallbackHelp: "editor.p25.fallback_help",
	// whether the radio refuses to transmit on a system with these fields, whatever its transmit setting says
	noTx: (f) => noTxNote(f) != null,
	// the notice the system form shows for such a system: { key, params }, or null
	noTxNote,
	// a third transmit choice in the system form: transmit without registering (the field set while the radio transmits)
	noRegField: "noReg",
	fields: () => [
		{ ...optHex("wacn", "editor.p25.wacn", 0xFFFFF, 5), help: "editor.p25.wacn_help", section: "identity" },
		{ ...optHex("sysid", "editor.p25.sysid", 0xFFF, 3), help: "editor.p25.any_help", section: "identity" },
		{ ...optHex("ccNac", "editor.p25.cc_nac", 0xFFF, 3), help: "editor.p25.any_help", section: "identity" },
		{ key: "skipEnc", label: "editor.p25.skip_enc", type: "bool", section: "calls", help: "editor.p25.skip_enc_help" },
		{ key: "holdS", label: "editor.p25.hold", type: "int", min: 0, max: 255, section: "calls", help: "editor.p25.hold_help" },
		{ key: "planOnly", label: "editor.p25.plan_only", type: "bool", section: "roaming", help: "editor.p25.plan_only_help" },
		{ key: "roamDbm", label: "editor.p25.roam_dbm", type: "int", min: -128, max: 127, section: "roaming", help: "editor.p25.roam_dbm_help" },
	],
	classes: [
		{
			cls: 1, name: "sites", group: true, groupLabel: "editor.p25.site_no", groupMax: 254,
			newEntry: (list) => ({ group: Math.min(254, list.reduce((n, e) => Math.max(n, e.group + 1), 0)), rfss: null, site: null }),
			decode: (body) => ({ rfss: u8(body, 0) === P25_UNKNOWN || !body.length ? null : body[0], site: u8(body, 1) === P25_UNKNOWN || body.length < 2 ? null : body[1] }),
			encode: (e, body) => {
				const v = grow(body, 2);
				v[0] = e.rfss ?? P25_UNKNOWN;
				v[1] = e.site ?? P25_UNKNOWN;
				return v;
			},
			fields: [{ ...byteOrUnknown("rfss", "editor.p25.rfss"), help: "editor.p25.unknown_help" }, { ...byteOrUnknown("site", "editor.p25.site"), help: "editor.p25.unknown_help" }],
		},
		{
			cls: 0, name: "control", group: true, groupLabel: "editor.p25.site_no", groupMax: 254, control: true,
			newEntry: (list) => ({ group: list[list.length - 1]?.group ?? 0, control: true, iden: 0, chanNo: 0, rxHz: 0, txHz: 0 }),
			decode: (body) => ({ iden: u16(body, 0) >> 12, chanNo: u16(body, 0) & 0x0FFF }),
			encode: (e, body) => {
				const v = grow(body, 10);
				put16(v, 0, ((e.iden & 15) << 12) | (e.chanNo & 0x0FFF));
				return v;
			},
			fields: [
				{ key: "rxHz", label: "editor.col.rx", type: "freq" },
				{ key: "txHz", label: "editor.col.tx", type: "freq", zero: true, txOnly: true },
				{ key: "iden", label: "editor.p25.iden", type: "int", min: 0, max: 15 },
				{ key: "chanNo", label: "editor.p25.chan_no", type: "int", min: 0, max: 4095 },
			],
		},
		{
			cls: 2, name: "plan", group: true, groupLabel: "editor.p25.iden", groupMax: 15,
			newEntry: (list) => ({ group: Math.min(15, list.reduce((n, e) => Math.max(n, e.group + 1), 0)), baseHz: 0, spacingHz: 12500, txOffsetHz: 0, bwHz: 12500, tdma: false, slots: 2 }),
			decode: (b) => ({
				baseHz: u32(b, 0), spacingHz: u32(b, 4), txOffsetHz: u32(b, 8) | 0, bwHz: u32(b, 12), tdma: u8(b, 16) === 1,
				slots: u8(b, 16) === 1 ? u8(b, 17) || 2 : 2,
			}),
			encode: (e, body) => {
				const v = grow(body, 18);
				put32(v, 0, e.baseHz);
				put32(v, 4, e.spacingHz);
				put32(v, 8, e.txOffsetHz >>> 0);
				put32(v, 12, e.bwHz);
				v[16] = e.tdma ? 1 : 0;
				v[17] = e.tdma ? e.slots & 0xFF : 0;
				return v;
			},
			fields: [
				{ key: "baseHz", label: "editor.p25.base", type: "freq" },
				{ key: "spacingHz", label: "editor.p25.spacing", type: "int", min: 1, max: 1000000 },
				{ key: "txOffsetHz", label: "editor.p25.tx_offset", type: "int", min: -2147483648, max: 2147483647, txOnly: true },
				{ key: "bwHz", label: "editor.p25.bw", type: "int", min: 0, max: 1000000 },
				{ key: "tdma", label: "editor.p25.tdma", type: "bool" },
				{ key: "slots", label: "editor.p25.slots", type: "int", min: 1, max: 8 },
			],
		},
	],
	secret: null,
	ownedKeys: () => [],
	validate(s, f, entries, problem) {
		const sites = entries.filter((e) => e.cls === 1);
		const groups = new Set(sites.map((e) => e.group));
		if (groups.size !== sites.length) problem.err("entries", "p25_site_twice");
		const plan = entries.filter((e) => e.cls === 2);
		if (new Set(plan.map((e) => e.group)).size !== plan.length) problem.err("entries", "p25_iden_twice");
		for (const e of entries.filter((x) => x.cls === 0 && x.control)) {
			if (sites.length && !groups.has(e.group)) problem.warn("entries", "p25_ctl_no_site", { site: e.group });
		}
	},
};

export const p25TrunkKind = {
	id: 3,
	feature: "P25_TRUNK",
	systemType: 3,
	contacts: true,
	ownFreqs: false,
	defaultTx: false,
	fallback: true,
	recordFields: ["contact", "rxList", "acceptBadCrc"],
	flags: { noFallback: 0x10 },
	newParams: () => ({ followAll: false }),
	decode: (b) => ({ followAll: (u8(b, 0) & 1) !== 0 }),
	encode: (p, prev) => {
		const v = grow(prev, 1);
		v[0] = (v[0] & ~1) | (p.followAll ? 1 : 0);
		return v;
	},
	fields: () => [{ key: "followAll", label: "editor.p25.follow_all", type: "bool" }],
	validate: (c, p, problem) => tgRange(c, problem),
};
