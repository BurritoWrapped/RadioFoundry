# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The RadioFoundry Authors
"""The radio on a MOTOTRBO trunked system, receive only: Capacity Plus (docs/spec/capacity-plus.md 4) and Connect Plus
(connect-plus.md 4), on a CONFIG_DMR_CAPPLUS build. Everything is read from the view's `capplus` section
(docs/spec/debuglink.md, section 41).

The system is the rig's own, on the air: --cp-rx-mhz is one of its trunked repeaters as the radio receives it and
--cp-cc that repeater's color code. The tests write a Capacity Plus system with that one repeater to the codeplug
(system slot CP_SYS, entry CP_RPT, and a tag on the zone's first DMR channel), so they need --allow-codeplug-write.
They refuse a key already in use and remove what they wrote after. The radio never transmits on a Capacity Plus channel.

Pass criteria:
- test_cp_view: cp.built=1 and every key of CP_KEYS present.
- test_cp_channel: selecting the tagged channel starts the system (cp.sys CP_SYS + 1, cp.unavail 0, cp.on 1). Within
  CAMP_S the radio camps on the Rest Channel (cp.state camped) on --cp-rx-mhz with color code --cp-cc, with System
  Status CSBKs heard (cp.csbk grows) and no other system (cp.other none). Another channel of the zone stops it
  (cp.on 0, cp.sys 0) within STOP_S.
- test_cp_ptt_refused (radio_tx): on the tagged channel PTT held for 2 s never keys the radio (core state never tx).
  Checked only when the channel's own TX frequency is in tx_mhz, since a broken refusal would key it there.
- test_cnp_channel (no RF needed): a Connect Plus system (Network ID CNP_NET, one control channel repeater on the
  tagged channel's own receive frequency) on the same channel starts the Connect Plus engine: cp.kind connect_plus,
  cp.net CNP_NET, cp.nchans 1, and the radio listens on that repeater (cp.rx_hz) while it hunts or camps. Another
  channel stops it.

    python3 -m pytest tests/hil/test_capplus.py -v -rs -s --allow-codeplug-write --cp-rx-mhz RX --cp-cc CC
"""
import time

import pytest

import rfoundry_debug
from rfoundry_debug import VIEW_SECTIONS, as_int, DebugLink, CPKV_SYSTEM, CPKV_SYS_CHAN, CPKV_CH_TAG
from rfoundry_hil import skip
from hil_config import rig, tx_allowed

SECTION = "capplus"
CP_KEYS = ("cp.built", "cp.on", "cp.sys", "cp.unavail", "cp.state", "cp.site", "cp.rest_lsn", "cp.rpt",
           "cp.slot", "cp.cc", "cp.rx_hz", "cp.confirmed", "cp.no_system", "cp.other", "cp.unmapped",
           "cp.unmapped_rpt", "cp.nchans", "cp.own_id", "cp.loss_ms", "cp.call_group", "cp.call_dst", "cp.call_src",
           "cp.call_lsn", "cp.call_voice", "cp.csbk", "cp.crc_bad", "cp.hunts", "cp.followed", "cp.returns",
           "cp.tunes", "cp.taps", "cp.taken")
CP_KEYS += ("cp.kind", "cp.net", "cp.ctl", "cp.other_net", "cp.grant", "cp.grants", "cp.held")
CP_SYS = 7          # the codeplug system slot the tests write (the last: the user's come first)
CP_RPT = 0xF0       # the system entry they write (CPKV_SYS_CHAN + it)
CP_RPT_NO = 1       # the repeater's number in the system
CNP_NET = 141       # the Connect Plus Network ID test_cnp_channel writes
CAMP_S = 30.0       # the hunt's passes, then a beacon (about every 2 s) or a call's System Status
STOP_S = 5.0


def cp(radio):
    return radio.link.view([SECTION])


def num(v, key):
    n = as_int(v.get(key))
    assert n is not None, f"{key} missing or not a number: {v.get(key)!r}"
    return n


def wait_cp(radio, pred, timeout, what):
    return radio.wait_for(pred, timeout, interval=0.2, sections=(SECTION, "core"), what=what)


@pytest.fixture
def capplus(radio):
    if "DMR_CAPPLUS" not in radio.features():
        skip("not_built", "built without Capacity Plus (CONFIG_DMR_CAPPLUS=n)")
    if SECTION not in VIEW_SECTIONS or not hasattr(DebugLink, "cp_system_record"):
        skip("not_built", "tools/rfoundry_debug.py has no capplus view section or records (older tool)")
    if cp(radio).get("cp.built") != "1":
        skip("not_built", "the firmware has no capplus view section (older firmware)")
    return radio


def tagged_channel(radio, records):
    """A system in codeplug slot CP_SYS made by records(channel view) -> (system record, repeater record), and a tag
    making the zone's first DMR channel one of its channels; yields (the channel view, its zone position, another
    position). Removed after."""
    L = radio.link
    radio.go_home()
    if radio.core().get("vfo") == "1":
        L.vfo(False)
    size = as_int(radio.core().get("zone_size")) or 0
    if size < 2:
        skip("state", "the zone has one channel: the test steps off the trunked channel to stop it")
    for pos in range(size):
        L.zone_pos(pos)
        time.sleep(0.3)
        c = as_int(radio.core().get("channel_number"))
        ch = radio.view(["channel"])
        if c and ch.get("ch.mode") == "dmr":
            break
    else:
        skip("state", "no DMR channel in the zone in use: select a zone that has one")
    keys = (CPKV_SYSTEM + CP_SYS, CPKV_SYS_CHAN + CP_RPT, CPKV_CH_TAG + c - 1)
    for k in keys:
        if L.cpkv_get(k) is not None:
            skip("state", f"codeplug key {k:#06x} is in use: the test won't write over the user's set-up")
    other = (pos + 1) % size

    def select():
        L.zone_pos(other)
        time.sleep(0.5)
        L.zone_pos(pos)

    try:
        system, rpt = records(ch)
        L.cpkv_set(keys[0], system)
        L.cpkv_set(keys[1], rpt)
        # base_own: the tag goes on the user's channel as it is, so removing it leaves the channel as it was
        L.cpkv_set(keys[2], DebugLink.cp_tag_record(CP_SYS, ch.get("ch.name", ""), base_own=True))
        select()
        yield ch, pos, other
    finally:
        L.ptt(False)
        for k in keys:
            L.cpkv_remove(k)
        select()


@pytest.fixture
def cp_channel(capplus, pytestconfig):
    """A Capacity Plus system with the rig's repeater on the zone's first DMR channel; yields (rx Hz, cc, the
    channel's zone position, another position)"""
    rx = round(rig(pytestconfig, "cp-rx-mhz", "a Capacity Plus repeater at the rig") * 1e6)
    cc = int(rig(pytestconfig, "cp-cc", "that repeater's color code"))
    records = lambda ch: (DebugLink.cp_system_record("HIL Cap+"), DebugLink.cp_rpt_record(CP_SYS, CP_RPT_NO, rx, cc=cc))
    for _, pos, other in tagged_channel(capplus, records):
        yield rx, cc, pos, other


@pytest.fixture
def cnp_channel(capplus):
    """A Connect Plus system, Network ID CNP_NET, site 1, its one control channel repeater (LCN 1) on the channel's
    own receive frequency; yields (that frequency, the channel's zone position, another position). Needs no system on
    the air"""
    if not hasattr(rfoundry_debug, "CP_SYS_CNP"):
        skip("not_built", "tools/rfoundry_debug.py has no Connect Plus records (older tool)")
    got = {}

    def records(ch):
        got["rx"] = as_int(ch.get("ch.rx_hz"))
        if not got["rx"]:
            skip("state", "the channel view gives no ch.rx_hz")
        return (DebugLink.cp_system_record("HIL CNP", kind=rfoundry_debug.CP_SYS_CNP, network=CNP_NET),
                DebugLink.cp_rpt_record(CP_SYS, 1, got["rx"], cc=1, site=1, trunked=True))
    for _, pos, other in tagged_channel(capplus, records):
        yield got["rx"], pos, other


@pytest.mark.feature("dmr_capplus")
def test_cp_view(capplus):
    v = cp(capplus)
    missing = [k for k in CP_KEYS if k not in v]
    assert not missing, f"capplus view lacks {missing}"


@pytest.mark.feature("dmr_capplus")
@pytest.mark.codeplug_write
def test_cp_channel(capplus, cp_channel):
    rx, cc, pos, other = cp_channel
    try:
        v = wait_cp(capplus, lambda x: x.get("cp.on") == "1", STOP_S, "the Capacity Plus channel started")
        assert num(v, "cp.sys") == CP_SYS + 1, f"cp.sys {v.get('cp.sys')}: not the codeplug's system"
        assert v.get("cp.unavail") == "0", "a system with a trunked repeater is unavailable"
        csbk0 = num(v, "cp.csbk")
        v = wait_cp(capplus, lambda x: x.get("cp.state") == "camped", CAMP_S, "camped on the Rest Channel")
        assert num(v, "cp.rx_hz") == rx, f"camped on {v.get('cp.rx_hz')} Hz, not --cp-rx-mhz"
        assert num(v, "cp.cc") == cc, f"color code {v.get('cp.cc')}, not --cp-cc"
        assert v.get("cp.other") == "none", f"another system heard: {v.get('cp.other')}"
        assert num(v, "cp.csbk") > csbk0, "camped without a CSBK heard"
        print(f"camped: Rest Channel LSN {v.get('cp.rest_lsn')}, slot {v.get('cp.slot')}, hunts {v.get('cp.hunts')}")
        capplus.link.zone_pos(other)
        wait_cp(capplus, lambda x: x.get("cp.on") == "0" and x.get("cp.sys") == "0", STOP_S,
                "the system stopped on another channel")
    except AssertionError:
        print("capplus view:", cp(capplus))
        raise


@pytest.mark.feature("dmr_capplus")
@pytest.mark.codeplug_write
@pytest.mark.radio_tx
def test_cp_ptt_refused(capplus, cp_channel):
    wait_cp(capplus, lambda x: x.get("cp.on") == "1", STOP_S, "the Capacity Plus channel started")
    mhz = (as_int(capplus.core().get("tx_hz")) or 0) / 1e6
    if not tx_allowed(None, mhz):
        # Were the refusal broken, PTT would key the channel's own frequency: only on one the rig may use
        skip("opt_in", f"PTT refusal not checked: the channel's own TX frequency {mhz:.5f} MHz isn't in tx_mhz")
    L = capplus.link
    L.ptt(True, 3000)
    try:
        end = time.monotonic() + 2.0
        while time.monotonic() < end:
            assert str(capplus.core().get("state", "")).lower() != "tx", "PTT keyed a Capacity Plus channel"
            time.sleep(0.1)
    finally:
        L.ptt(False)


@pytest.mark.feature("dmr_capplus")
@pytest.mark.codeplug_write
def test_cnp_channel(capplus, cnp_channel):
    rx, pos, other = cnp_channel
    try:
        v = wait_cp(capplus, lambda x: x.get("cp.on") == "1", STOP_S, "the Connect Plus channel started")
        assert v.get("cp.kind") == "connect_plus", f"cp.kind {v.get('cp.kind')}: not the Connect Plus engine"
        assert num(v, "cp.sys") == CP_SYS + 1 and v.get("cp.unavail") == "0", "the system isn't the one written"
        assert num(v, "cp.net") == CNP_NET and num(v, "cp.nchans") == 1, "the Network ID or repeater wasn't read"
        assert v.get("cp.state") in ("hunt", "camped", "follow"), f"cp.state {v.get('cp.state')}"
        assert num(v, "cp.rx_hz") == rx, f"listening on {v.get('cp.rx_hz')} Hz, not the control channel repeater"
        print(f"Connect Plus: state {v.get('cp.state')}, other {v.get('cp.other')}, hunts {v.get('cp.hunts')}")
        capplus.link.zone_pos(other)
        wait_cp(capplus, lambda x: x.get("cp.on") == "0" and x.get("cp.sys") == "0", STOP_S,
                "the system stopped on another channel")
    except AssertionError:
        print("capplus view:", cp(capplus))
        raise
