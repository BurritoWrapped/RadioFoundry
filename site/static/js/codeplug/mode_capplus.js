// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// The MOTOTRBO trunked mode module of the Codeplug Editor (docs/spec/mototrbo-trunked-codeplug.md): kind 6 and system
// type 6 on the channel-mode layer (channelmodes.js), a Capacity Plus, Linked Capacity Plus or Connect Plus system by
// its kind. Receive only: a system is always listen only and a channel never transmits. Bytes to fields and back; the
// fields the pages show are declared here as data (modes.js says how).

import { u8, u16, u32, put16, grow } from "./modebytes.js";

export const CP_BLOCK = 6, CP_CHANS = 32, CP_RPT = 16, CP_REVERT = 253, CP_SITES = 15, CP_LOSS_MAX = 65, CP_ID_MAX = 0xFFFF;
// Connect Plus (connect-plus.md 1): LCNs 1-15, sites 1-254 (an entry's group 255 is the whole system's), 24-bit IDs,
// a 12-bit Network ID after the Capacity Plus fields
export const CNP_BLOCK = 8, CNP_LCN = 15, CNP_SITES = 254, CNP_ID_MAX = 0xFFFFFF, CNP_NETWORK_MAX = 0xFFF;
// The system kinds, octet 0 (1)
export const KIND = { capplus: 0, lcp: 1, cnp: 2 };

// The options word (1): the bits the editor knows, by field. Others are kept as stored. Connect Plus reads only the
// private call and monitor bits
export const OPTS = { allCall: 0x0001, privateCalls: 0x0002, monitor: 0x0004, emergency: 0x0008, acceptBadCrc: 0x0010 };
const OPT_MASK = Object.values(OPTS).reduce((a, b) => a | b, 0);
const CNP_OPTS = new Set(["privateCalls", "monitor"]);

const isCnp = (s) => s.kind === KIND.cnp;
const sited = (s) => s.kind === KIND.lcp || s.kind === KIND.cnp;

export function newCapplusSystem() {
	return { kind: KIND.capplus, allCall: true, privateCalls: true, monitor: false, emergency: true, acceptBadCrc: false, lossS: 0, homeSite: 0, fallbackHold: 0, network: 0 };
}

// The block as the radio reads it: a missing field is 0, a loss time over 65 s is 65, a home site out of the kind's
// range is none. The kind is kept whole (one this editor doesn't know round-trips); the Network ID reads 0 unless
// both its octets are there
export function decodeCapplus(v) {
	const opts = u16(v, 1);	// 0 unless both octets are there
	const kind = u8(v, 0);
	const home = u8(v, 4);
	const s = {
		kind, lossS: Math.min(u8(v, 3), CP_LOSS_MAX), homeSite: home <= (kind === KIND.cnp ? CNP_SITES : CP_SITES) ? home : 0,
		fallbackHold: u8(v, 5), network: u16(v, 6) & CNP_NETWORK_MAX,
	};
	for (const [k, bit] of Object.entries(OPTS)) s[k] = (opts & bit) !== 0;
	return s;
}

export function encodeCapplus(s, prev) {
	// a Connect Plus block holds the Network ID; another keeps its length unless it was longer already
	const v = grow(prev, isCnp(s) ? CNP_BLOCK : CP_BLOCK);
	v[0] = s.kind & 0xFF;
	put16(v, 1, (u16(v, 1) & ~OPT_MASK) | Object.entries(OPTS).reduce((a, [k, bit]) => a | (s[k] ? bit : 0), 0));
	v[3] = Math.min(s.lossS & 0xFF, CP_LOSS_MAX);
	v[4] = s.homeSite & 0xFF;
	v[5] = s.fallbackHold & 0xFF;
	if (v.length >= CNP_BLOCK) put16(v, 6, (u16(v, 6) & ~CNP_NETWORK_MAX) | ((s.network ?? 0) & CNP_NETWORK_MAX));
	return v;
}

// A repeater entry (2) as the radio takes it for a system of kind: {site, num, cc, revert, control, rxHz, txHz}, or
// null when it is skipped (a body under 11 octets, no frequency, a number out of range for its kind, a site out of
// range on LCP and Connect Plus). Flag bit 0: a trunked repeater on Capacity Plus (clear: data revert, revert), a
// control channel repeater on Connect Plus (control)
export function radioRepeater(kind, flags, group, body) {
	if (!body || body.length < 11) return null;
	const flag = (flags & 1) !== 0, num = u16(body, 0), rxHz = u32(body, 2);
	if (!rxHz || num < 1) return null;
	const cnp = kind === KIND.cnp;
	if (num > (cnp ? CNP_LCN : flag ? CP_RPT : CP_REVERT)) return null;
	if (cnp && !(group >= 1 && group <= CNP_SITES)) return null;
	if (kind === KIND.lcp && !(group >= 1 && group <= CP_SITES)) return null;
	return { site: cnp || kind === KIND.lcp ? group : 0, num, cc: body[10] & 0x0F, revert: !cnp && !flag, control: cnp && flag, rxHz, txHz: u32(body, 6) };
}

const OPT_SECTION = { allCall: "calls", privateCalls: "calls", monitor: "calls", emergency: "calls", acceptBadCrc: "radio" };
const optionFields = () => Object.keys(OPTS).map((k) =>
	({ key: k, label: `editor.capplus.opt.${k}`, type: "bool", section: OPT_SECTION[k], help: `editor.capplus.opt.${k}_help`,
		show: (s) => !isCnp(s) || CNP_OPTS.has(k) }));

const KIND_NAMES = ["Capacity Plus", "Linked Capacity Plus", "Connect Plus"];

export const capplusSystem = {
	id: 6,
	feature: "DMR_CAPPLUS",
	idLen: 0,		// the system sends no identity the radio could check
	defaultTx: false,
	label: "editor.mode_name.DMR_CAPPLUS",
	// receive only: the radio never transmits on any MOTOTRBO trunked system
	noTx: () => true,
	ownIdMax: (s) => (isCnp(s) ? CNP_ID_MAX : CP_ID_MAX),
	noControlProblem: "capplus_no_rpt",
	ownIdListen: true,	// receive only, yet private calls to the own ID are heard
	newFields: newCapplusSystem,
	decode: decodeCapplus,
	encode: encodeCapplus,
	identity: (s) => (isCnp(s) ? `Connect Plus · NET ${s.network || "*"}` : KIND_NAMES[s.kind] ?? "?"),
	sections: [
		{ id: "identity", intro: "editor.capplus.intro.identity" },
		{ id: "radio" },
		{ id: "calls" },
		{ id: "fallback" },
		{ id: "sharing" },
	],
	fields: () => [
		{ key: "kind", label: "editor.capplus.kind", type: "select", options: () => [[0, "editor.capplus.kind0"], [1, "editor.capplus.kind1"], [2, "editor.capplus.kind2"]], section: "identity", help: "editor.capplus.kind_help" },
		{ key: "network", label: "editor.capplus.network", type: "int", min: 0, max: CNP_NETWORK_MAX, section: "identity", help: "editor.capplus.network_help", show: isCnp },
		{ key: "homeSite", label: "editor.capplus.home_site", type: "int", min: 0, max: (f) => (isCnp(f) ? CNP_SITES : CP_SITES), section: "identity", help: "editor.capplus.home_site_help", show: sited },
		{ key: "lossS", label: "editor.capplus.loss", type: "int", min: 0, max: CP_LOSS_MAX, section: "radio", help: "editor.capplus.loss_help" },
		...optionFields(),
		{ key: "fallbackHold", label: "editor.capplus.fallback_hold", type: "int", min: 0, max: 255, section: "fallback", help: "editor.capplus.fallback_hold_help" },
	],
	classes: [
		{
			// the generic control flag (bit 0): a trunked repeater on Capacity Plus (clear: data revert), a control
			// channel repeater on Connect Plus (clear: traffic only)
			cls: 0, name: "repeaters", group: true, groupLabel: "editor.capplus.site", groupMax: CNP_SITES, control: true,
			newEntry: (list) => {
				const last = list[list.length - 1];
				return { group: last?.group ?? 0, control: true, chan: Math.min(CP_RPT, (last?.chan ?? 0) + 1), rxHz: 0, txHz: 0, cc: last?.cc ?? 1 };
			},
			decode: (body) => ({ cc: u8(body, 10) & 0x0F }),
			encode: (e, body) => {
				const v = grow(body, 11);
				v[10] = (v[10] & 0xF0) | (e.cc & 0x0F);
				return v;
			},
			fields: [
				{ key: "control", label: "editor.capplus.trunked", type: "bool" },
				{ key: "chan", label: "editor.capplus.repeater", type: "int", min: 1, max: CP_REVERT },
				{ key: "rxHz", label: "editor.col.rx", type: "freq" },
				{ key: "txHz", label: "editor.col.tx", type: "freq", zero: true },
				{ key: "cc", label: "editor.col.cc", type: "select", options: () => [...Array(16).keys()].map((n) => [n, String(n)]) },
			],
		},
	],
	secret: null,
	ownedKeys: () => [],
	validate(s, f, entries, problem) {
		const rpts = entries.filter((e) => e.cls === 0);
		if (rpts.length > CP_CHANS) problem.warn("entries", "too_many", { max: CP_CHANS, count: rpts.length });
		if (f.kind > KIND.cnp) {
			problem.err("kind", "capplus_kind", { kind: f.kind });
			return;
		}
		if (isCnp(f)) {
			validateCnp(f, rpts, problem);
			return;
		}
		const lcp = f.kind === KIND.lcp;
		if (rpts.some((e) => e.control && !(e.chan >= 1 && e.chan <= CP_RPT))) problem.err("entries", "capplus_rpt_range", { max: CP_RPT });
		if (lcp && rpts.some((e) => !(e.group >= 1 && e.group <= CP_SITES))) problem.err("entries", "capplus_site_range", { max: CP_SITES });
		const seen = new Set();
		for (const e of rpts.filter((x) => x.control)) {
			const k = `${lcp ? e.group : 0}:${e.chan}`;
			if (seen.has(k)) {
				problem.err("entries", "capplus_rpt_twice", { number: e.chan });
				break;
			}
			seen.add(k);
		}
		if (lcp && f.homeSite && !rpts.some((e) => e.control && e.group === f.homeSite)) problem.warn("homeSite", "capplus_home_site", { site: f.homeSite });
	},
};

// Connect Plus (connect-plus.md 1.2, 1.3): LCNs 1-15, sites 1-254, each LCN once per site, at least one control channel
// repeater on every site
function validateCnp(f, rpts, problem) {
	if (rpts.some((e) => !(e.chan >= 1 && e.chan <= CNP_LCN))) problem.err("entries", "cnp_lcn_range", { max: CNP_LCN });
	if (rpts.some((e) => !(e.group >= 1 && e.group <= CNP_SITES))) problem.err("entries", "capplus_site_range", { max: CNP_SITES });
	const seen = new Set();
	for (const e of rpts) {
		const k = `${e.group}:${e.chan}`;
		if (seen.has(k)) {
			problem.err("entries", "cnp_lcn_twice", { number: e.chan, site: e.group });
			break;
		}
		seen.add(k);
	}
	const sites = [...new Set(rpts.map((e) => e.group))].sort((a, b) => a - b);
	const bare = sites.find((site) => !rpts.some((e) => e.group === site && e.control));
	if (bare !== undefined) problem.err("entries", "cnp_no_control", { site: bare });
	if (f.homeSite && !rpts.some((e) => e.control && e.group === f.homeSite)) problem.warn("homeSite", "capplus_home_site", { site: f.homeSite });
}

export const capplusKind = {
	id: 6,
	feature: "DMR_CAPPLUS",
	systemType: 6,
	contacts: true,		// the talkgroups followed are the RX group list's and the contact's
	recordFields: ["contact", "rxList", "dmrId"],
	ownFreqs: false,	// the record holds the system's first trunked repeater
	freqsNote: "editor.capplus.freqs_system",
	defaultTx: false,	// receive only
	fallback: true,
	flags: { noFallback: 0x10 },
	newParams: () => ({}),
	decode: () => ({}),
	encode: (p, prev) => prev ?? new Uint8Array(0),
	fields: () => [],
	validate: (c, p, problem) => {
		if (c.tagTx) problem.err("rxOnly", "capplus_rx_only");
	},
};
