#!/usr/bin/env python3
"""Checks for board v1.2. Exit code 1 on any failure.

1. KiCad ERC: only known, explained violations allowed.
2. The netlist KiCad exports from the schematic equals circuit.py exactly, and so do value, footprint and LCSC number
   of every part in the schematic and on the board.
3. Board: pad nets, vias in pads, track widths, ground plane, printed texts, copper in the buck area, KiCad DRC.
4. Design rules from docs/design.md, checked on the circuit (relays, gating, pull-ups, cable, firmware pins), and the
   voltages and times that follow from the part values.
   circuit.lock.json holds the whole accepted circuit: every part, value, footprint, part number and pin, and the
   rotations for the order files. ANY difference fails, until it is accepted on purpose with
   python3 scripts/check.py --accept "reason" (prints what changed).
5. With --fab: the order files in hardware/fab/ equal a fresh export of the board. Run it after gen_fab.py, before every order.
"""
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

import circuit
import sexp

SCRIPTS = pathlib.Path(__file__).resolve().parent
HW = SCRIPTS.parent / "hardware"
SCH = HW / "v1.2.kicad_sch"
PCB = HW / "v1.2.kicad_pcb"
FIRMWARE = pathlib.Path(os.environ.get("PICO_FLEXRAY_DIR", SCRIPTS.parent / "external/pico-flexray"))
ALLOWED_ERC = {
    # The Pico symbol marks GND and AGND as power outputs; on the module both are ground.
    ("pin_to_pin", "U2 Pin 3", "U2 Pin 33"),
}

failures = []


def fail(msg):
    failures.append(msg)
    print("FAIL", msg)


def ok(msg):
    print("ok  ", msg)


def run(cmd):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=600)


# ------------------------------------------------------------------ 1. ERC
def check_erc(tmp):
    rpt = tmp / "erc.txt"
    run(["kicad-cli", "sch", "erc", "--severity-all", "-o", str(rpt), str(SCH)])
    text = rpt.read_text()
    blocks = re.split(r"\n(?=\[)", text)
    bad = 0
    for b in blocks:
        m = re.match(r"\[(\w+)\]", b)
        if not m:
            continue
        kind = m.group(1)
        syms = tuple(re.findall(r"Symbol (\S+ Pin \S+)", b))
        if (kind,) + syms in ALLOWED_ERC:
            continue
        bad += 1
        fail("ERC: " + " ".join(b.split())[:200])
    if not bad:
        ok("ERC: no violations except the known Pico GND/AGND one")


# ------------------------------------------------------------------ 2. netlist
def check_netlist(tmp):
    net = tmp / "v1.2.net"
    r = run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadsexpr", "-o", str(net), str(SCH)])
    if r.returncode:
        fail("netlist export: " + r.stderr[:300])
        return
    tree = sexp.parse(net.read_text())
    sch_groups = set()
    for n in sexp.find(sexp.first(tree, "nets"), "net"):
        name = sexp.first(n, "name")[1]
        nodes = frozenset((sexp.first(nd, "ref")[1], sexp.first(nd, "pin")[1]) for nd in sexp.find(n, "node")
                          if not sexp.first(nd, "ref")[1].startswith("#"))
        if name.startswith("unconnected-") or len(nodes) < 1:
            continue
        # a net local to one page is called "/<page>/<net>"; two pages with the same local name would show up here
        sch_groups.add((name.split("/")[-1], nodes))
    want = set()
    for name, members in circuit.nets().items():
        if name.startswith("NC_"):
            continue
        nodes = frozenset(m for m in members if not m[0].startswith("#"))
        if nodes:
            want.add((name, nodes))
    comps = {}
    for c in sexp.find(sexp.first(tree, "components"), "comp"):
        fields = {sexp.first(f, "name")[1]: (f[2] if len(f) > 2 else "") for f in sexp.find(sexp.first(c, "fields") or [], "field")}
        comps[sexp.first(c, "ref")[1]] = (sexp.first(c, "value")[1], sexp.first(c, "footprint")[1] if sexp.first(c, "footprint") else "", fields.get("LCSC", ""))
    same_parts("schematic", comps)
    if sch_groups == want:
        ok(f"netlist: schematic equals circuit.py ({len(want)} nets)")
    else:
        for x in sorted(want - sch_groups)[:10]:
            fail(f"netlist: in circuit.py but not schematic: {x[0]} {sorted(x[1])[:6]}")
        for x in sorted(sch_groups - want)[:10]:
            fail(f"netlist: in schematic but not circuit.py: {x[0]} {sorted(x[1])[:6]}")


def same_parts(where, comps):
    """comps: ref -> (value, footprint, LCSC number)"""
    bad = 0
    for p in circuit.PARTS:
        if p["ref"].startswith("#"):
            continue
        want, have = (p["value"], p["footprint"].split(":")[-1], p["lcsc"]), comps.get(p["ref"])
        if have is None or (have[0], have[1].split(":")[-1], have[2]) != want:
            bad += 1
            fail(f"{where}: {p['ref']} is {have}, circuit.py says {want}")
    if not bad:
        ok(f"{where}: value, footprint and LCSC number of every part as in circuit.py")


def check_drawing():
    """Readable drawing: the parts of a circuit are joined by wires, not only by labels."""
    wired = labels = 0
    pages = sorted(HW.glob("v1.2-*.kicad_sch"))
    for f in pages:
        tree = sexp.parse(f.read_text())
        labels += len(sexp.find(tree, "label")) + len(sexp.find(tree, "global_label"))
        wired += len(sexp.find(tree, "junction"))
    if wired > 100 and labels < 200:
        ok(f"drawing: {wired} wire junctions, {labels} labels on {len(pages)} pages")
    else:
        fail(f"drawing: {wired} junctions and {labels} labels: parts are not joined by wires")


# ------------------------------------------------------------------ 3. design rules
P = {p["ref"]: p for p in circuit.PARTS}
NETS = circuit.nets()


def pin(ref, num):
    return P[ref]["pins"][str(num)]


def resistors_between(a, b):
    out = []
    for p in circuit.PARTS:
        if p["symbol"] == "Device:R" and {p["pins"]["1"], p["pins"]["2"]} == {a, b}:
            out.append(p)
    return out


# Every pin on the nets that decide whether a link is split, terminated or driven, or whether 5 V is cut off. One extra
# part here (a pull-up, a bridge around a gate, a resistor across a pair) could defeat the bypass, so the lists are exact.
SAFETY_NETS = {
    "HWOK": "U10.4 R60.1 R94.1 R98.1 R99.1 R100.1 U11.1 TP13.1 U12.2 U13.2", "HWOK_L": "R100.2 U11.12 U11.13",
    "WDO": "U7.8 R32.1 JP1.1 U10.1 TP15.1",
    "RAIL_OK": "U8.13 R52.1 R53.2 R54.1 JP2.1 U10.3 U14.1",
    "V5_OK": "U8.14 R57.1 R58.2 R59.1 U10.6",
    "BGE_REQ": "U2.4 R95.1", "BGE_RQ": "R95.2 U11.2 R61.1", "BGE": "U11.3 U11.5 U11.10 TP16.1",
    "RELAY_REQ_1": "U2.22 R96.1", "RELAY_RQ_1": "R96.2 U11.4 R62.1 U12.1", "RELAY_1": "U11.6 R72.1 LED5.2 TP17.1 U3.5 U4.5", "Q1_G": "Q1.1 R72.2 R73.1",
    "RELAY_REQ_2": "U2.24 R97.1", "RELAY_RQ_2": "R97.2 U11.9 R63.1 U13.1", "RELAY_2": "U11.8 R76.1 LED6.2 TP18.1 U5.5 U6.5", "Q2_G": "Q2.1 R76.2 R77.1",
    "K1_COIL": "K1.8 Q1.3 D15.2", "K2_COIL": "K2.8 Q2.3 D17.2", "Q4_G": "Q4.1 U12.4 R78.1", "Q5_G": "Q5.1 U13.4 R79.1",
    "K1_HI": "K1.1 Q4.3 D16.2 D24.2", "K2_HI": "K2.1 Q5.3 D18.2 D25.2",
    "BUCK_EN": "U1.2 R88.2 R89.1 C40.1 U14.7 D26.1", "BUCK_FB": "U1.1 R4.2 R5.1",
    "SNS_OV": "U14.2 U14.6 R90.2 R91.1 C42.1", "OV_REF": "U14.3 U14.5 R92.2 R93.1 C45.1", "OV_MID": "C41.2 C44.1", "OV_VCC": "U14.8 C41.1 D27.1 D28.1", "VREF": "U8.4 U8.6 U8.8 U8.10 U9.1 R34.2 R92.1",
    "CAR1_P": "J1.4 D7.1 K1.3 U3.13 TP30.1", "CAR1_M": "J1.3 D7.2 K1.7 U3.12 R70.2 TP31.1",
    "MOD1_P": "J1.2 D8.1 K1.2 U4.13 R71.2 TP32.1", "MOD1_M": "J1.1 D8.2 K1.6 U4.12 TP33.1",
    "CAR2_P": "J3.6 D9.1 K2.3 U5.13 TP34.1", "CAR2_M": "J3.5 D9.2 K2.7 U5.12 R74.2 TP35.1",
    "MOD2_P": "J3.3 D10.1 K2.2 U6.13 R75.2 TP36.1", "MOD2_M": "J3.2 D10.2 K2.6 U6.12 TP37.1",
    "K1_T1": "K1.4 R70.1", "K1_T2": "K1.5 R71.1", "K2_T1": "K2.4 R74.1", "K2_T2": "K2.5 R75.1",
}


def check_single_parts():
    """Faults that one part or one solder bridge must not be able to cause (draft 4)."""
    before = len(failures)
    # the supplies of the monitors: a shorted capacitor there would silence them all
    for n in ("OV_VCC",):
        for p in circuit.PARTS:
            if p["symbol"].startswith("Device:C") and set(p["pins"].values()) == {n, "GND"}:
                fail(f"{p['ref']} alone from {n} to ground: shorted, it switches off all supply monitoring. Two in series")
    # HWOK beside an output that depends on it: a solder bridge would hold it up
    for ref, outputs in (("U11", (3, 6, 8, 11)),):
        for o in outputs:
            for q in (o - 1, o + 1):
                if q not in (7, 14) and pin(ref, q) == "HWOK":
                    fail(f"{ref}: HWOK on pin {q} beside output {o}")
    # leakage of a clamp diode when hot shifts the thresholds that decide HWOK; these nodes never go negative
    for ref in ("D13", "D14"):
        if P[ref]["lcsc"]:
            fail(f"{ref} must stay empty")
    if len(failures) == before:
        ok("no single capacitor or solder bridge silences the supply monitors or latches HWOK")


def check_safety_nets():
    before = len(failures)
    for net, want in SAFETY_NETS.items():
        got, want = {".".join(m) for m in NETS.get(net, []) if m[0][0] != "#"}, set(want.split())
        if got != want:
            fail(f"{net}: unexpected {sorted(got - want)}, missing {sorted(want - got)}")
    if len(failures) == before:
        ok(f"nothing else is connected to the {len(SAFETY_NETS)} gating, coil, cut-off and bus nets")


def check_rules():
    check_safety_nets()
    # Relays: G6K-2 symbol: 3 COM1, 2 NC1, 4 NO1, 6 COM2, 7 NC2, 5 NO2, 1 coil +, 8 coil -
    for link, k in ((1, "K1"), (2, "K2")):
        car, mod = f"CAR{link}", f"MOD{link}"
        nc_pairs = {frozenset((pin(k, 3), pin(k, 2))), frozenset((pin(k, 6), pin(k, 7)))}
        if nc_pairs == {frozenset((f"{car}_P", f"{mod}_P")), frozenset((f"{car}_M", f"{mod}_M"))}:
            ok(f"{k}: unpowered contacts join {car} and {mod} P-P and M-M")
        else:
            fail(f"{k}: bypass contacts wrong: {nc_pairs}")
        t1 = resistors_between(pin(k, 4), f"{car}_M")
        t2 = resistors_between(pin(k, 5), f"{mod}_P")
        if pin(k, 3) == f"{car}_P" and pin(k, 6) == f"{mod}_M" and t1 and t2 and \
                t1[0]["value"].startswith("100 ") and t2[0]["value"].startswith("100 "):
            ok(f"{k}: powered, car side and module side each get 100 ohm through NO contacts")
        else:
            fail(f"{k}: termination wiring wrong")

    # Gating: BGE and relay drives only from the AND gate with HWOK
    # BGE = BGE_REQ AND HWOK; each relay = its request AND BGE (so a link is never split with
    # transmitters disabled, and nothing moves without HWOK)
    gate = {"BGE": ("BGE_RQ", "HWOK", 3, 1, 2), "RELAY_1": ("RELAY_RQ_1", "BGE", 6, 4, 5),
            "RELAY_2": ("RELAY_RQ_2", "BGE", 8, 9, 10)}
    for out, (req, en, y, a, b) in gate.items():
        outputs = {"3", "6", "8", "11"}  # 74x08 gate outputs
        drivers = [m for m in NETS[out] if m[0] == "U11" and m[1] in outputs]
        if drivers == [("U11", str(y))] and {pin("U11", a), pin("U11", b)} == {req, en}:
            ok(f"{out} = {req} AND {en} (U11 pin {y})")
        else:
            fail(f"{out}: gating wrong")
    before = len(failures)
    for link in (1, 2):
        if pin(f"Q{link}", 1) != f"Q{link}_G" or not resistors_between(f"RELAY_{link}", f"Q{link}_G"):
            fail(f"Q{link} gate not driven from RELAY_{link}")
    if len(failures) == before:
        ok("relay MOSFETs driven only from the gated RELAY_n")
    # two switches per coil on opposite sides: lower Q1/Q2 to ground, upper Q4/Q5 from 5 V with own gate chips
    bad = 0
    for link, k, ql, qh, u, dc, dz, ds in ((1, "K1", "Q1", "Q4", "U12", "D15", "D16", "D24"),
                                           (2, "K2", "Q2", "Q5", "U13", "D17", "D18", "D25")):
        want = {f"{k}_COIL": {(k, "8"), (ql, "3"), (dc, "2")}, f"{k}_HI": {(k, "1"), (qh, "3"), (dz, "2"), (ds, "2")},
                f"{qh}_G": {(qh, "1"), (u, "4"), ("R78" if link == 1 else "R79", "1")}}
        for net, members in want.items():
            if set(NETS[net]) != members:
                bad += 1
                fail(f"{net}: {sorted(NETS[net])}, expected {sorted(members)}")
        if pin(ql, 2) != "GND" or pin(qh, 2) != "5V" or P[qh]["value"] != "AO3401A" or P[u]["value"] != "74LVC1G38" \
                or {pin(u, 1), pin(u, 2)} != {f"RELAY_RQ_{link}", "HWOK"} or (pin(u, 3), pin(u, 5)) != ("GND", "3V3") \
                or [r["value"] for r in resistors_between("5V", f"{qh}_G")] != ["10k"]:
            bad += 1
            fail(f"{k}: upper or lower coil switch wired wrong")
    if not bad:
        ok("each relay coil has its own switch on both sides, the upper one from RELAY_REQ_n AND HWOK (U12, U13)")
    import fault_sim
    n, held = fault_sim.analyse()
    unknown = [(c, " ".join(map(str, f)), k) for c, f, k in held if not fault_sim.known(c, f)]
    if unknown or fault_sim.UNSETTLED or n < 150:
        fail(f"relay faults that hold a link split: {unknown[:5]} (unsettled: {len(fault_sim.UNSETTLED)}, faults: {n})")
    else:
        ok(f"relay drive: {n} single faults simulated, every one that holds a relay has an accepted reason (fault_sim.known)")
    if set(NETS["COIL_OR"]) == {("D24", "1"), ("D25", "1"), ("R86", "1")} and pin("U2", 25) == "COIL_SENSE" \
            and [r["value"] for r in resistors_between("COIL_OR", "COIL_SENSE")] == ["2.2k"] \
            and [r["value"] for r in resistors_between("COIL_SENSE", "GND")] == ["4.7k"]:
        ok("COIL_SENSE: GP19 reads the upper coil switches through D24/D25")
    else:
        fail("COIL_SENSE wiring")
    # over-voltage cut-off on 5 V
    u14 = {n: pin("U14", n) for n in range(1, 9)}
    div = [resistors_between("5V", "SNS_OV"), resistors_between("SNS_OV", "GND"), resistors_between("VREF", "OV_REF")]
    if u14 == {1: "RAIL_OK", 2: "SNS_OV", 3: "OV_REF", 4: "GND", 5: "OV_REF", 6: "SNS_OV", 7: "BUCK_EN", 8: "OV_VCC"} \
            and (pin("D27", 2), pin("D28", 2)) == ("CMP_VCC", "5V") \
            and [[r["value"] for r in d] for d in div] == [["16.9k 0.1%"], ["15k 0.1%"], ["10k 1%"]] \
            and (pin("D26", 1), pin("D26", 2)) == ("BUCK_EN", "OV_HOLD") and resistors_between("OV_REF", "OV_HOLD"):
        ok("over-voltage: U14 pulls BUCK_EN and RAIL_OK low, and has its supply before 5 V rises")
    else:
        fail("over-voltage cut-off wired wrong")
    if pin("U1", 2) == "BUCK_EN" and [r["value"] for r in resistors_between("12V_SYS", "BUCK_EN")] == ["100k 1%"] \
            and [r["value"] for r in resistors_between("BUCK_EN", "GND")] == ["49.9k 1%"]:
        ok("BUCK_EN: divider keeps it below U14's 36 V at a 53 V clamp")
    else:
        fail("BUCK_EN divider")
    # surge clamps
    if all(P[d]["value"] == "SMBJ33CA" for d in ("D1", "D3")) and P["D23"]["value"] == "SMBJ24A" \
            and (pin("D23", 1), pin("D23", 2)) == ("COMMA_12V", "GND"):
        ok("surge clamps: SMBJ33CA on both inputs, SMBJ24A for the comma behind F3")
    else:
        fail("surge clamps")
    # external pull-downs of Pico inputs stay below the 8.2k of RP2350 erratum E9 (IGN_SENSE with ignition off)
    r84, r85 = P["R84"], P["R85"]
    if r84["value"] == "10k" and r85["value"] == "4.7k" and r85["pins"] == {"1": "IGN_SENSE", "2": "GND"}:
        ok("IGN_SENSE pull-down 4.7k (erratum E9)")
    else:
        fail("IGN_SENSE pull-down")
    if {pin("U10", 1), pin("U10", 3), pin("U10", 6)} == {"WDO", "RAIL_OK", "V5_OK"} and pin("U10", 4) == "HWOK":
        ok("HWOK = WDO AND RAIL_OK AND V5_OK (U10)")
    else:
        fail("HWOK gate inputs wrong")
    if {ref: pin(ref, 5) for ref, *_ in circuit.SIDES} == {"U3": "RELAY_1", "U4": "RELAY_1", "U5": "RELAY_2", "U6": "RELAY_2"}:
        ok("transmitters are enabled per link, together with that link's relay")
    else:
        fail("transceiver BGE pins")

    # Pull-downs on requests, pull-ups on TXEN, RUN only via JP1
    for req, gate_side in (("BGE_REQ", "BGE_RQ"), ("RELAY_REQ_1", "RELAY_RQ_1"), ("RELAY_REQ_2", "RELAY_RQ_2")):
        rs = resistors_between(gate_side, "GND")
        if rs and rs[0]["value"].startswith("4.7k") and [x["value"] for x in resistors_between(req, gate_side)] == ["1k"]:
            ok(f"{req}: 1k in series, 4.7k pull-down at the gate")
        else:
            fail(f"{req}: missing 4.7k pull-down")
    before = len(failures)
    for ref, ch, *_ in circuit.SIDES:
        if not resistors_between(f"{ch}_TXEN", "3V3"):
            fail(f"{ch}_TXEN: no pull-up")
    if len(failures) == before:
        ok("TXEN pull-ups on all four transceivers")
    if sorted(NETS["RUN"]) == [("JP1", "2"), ("U2", "30")]:
        ok("RUN: only the Pico and JP1")
    else:
        fail(f"RUN net: {NETS['RUN']}")
    if pin("U2", 10) == "WD_SET1_RB" and resistors_between("WD_SET1", "WD_SET1_RB"):
        ok("GP7 reads SET1 back (detects a disabled watchdog)")
    else:
        fail("SET1 readback missing")
    if resistors_between("WDI", "GND"):
        ok("WDI has a pull-down")
    else:
        fail("WDI floats")
    before = len(failures)
    for sns in ("SNS_A", "SNS_B", "SNS_RAIL", "SNS_5V"):
        if not any(p["symbol"] == "Device:C" and {p["pins"]["1"], p["pins"]["2"]} == {sns, "GND"} for p in circuit.PARTS):
            fail(f"{sns}: no filter capacitor")
    if len(failures) == before:
        ok("comparator inputs filtered")
    if pin("U7", 3) == "3V3" and pin("U7", 6) == "WD_SET1" and resistors_between("5V", "WD_SET1"):
        ok("TPS3430: SET0 high, SET1 from 5 V (watchdog off without 5 V)")
    else:
        fail("TPS3430 SET pins")
    # Pull-ups of RAIL_OK / V5_OK come from 5 V, not 3.3 V
    for n in ("RAIL_OK", "V5_OK"):
        if resistors_between("5V", n) and not resistors_between("3V3", n):
            ok(f"{n}: pulled up from 5 V only")
        else:
            fail(f"{n}: pull-up must come from 5 V")
    # No fixed termination across pass-through CAN
    before = len(failures)
    for h, l in (("KCAN_H", "KCAN_L"), ("AUX_H", "AUX_L")):
        if resistors_between(h, l):
            fail(f"fixed termination across {h}/{l}")
    if len(failures) == before:
        ok("no fixed termination on pass-through CAN")
    check_can_link()
    # USB alone must not power 5 V: nothing connects VBUS of the Pico
    if pin("U2", 40).startswith("NC_") and pin("D6", 1) == "VSYS" and pin("D6", 2) == "5V":
        ok("Pico VBUS unused; 5 V feeds VSYS through D6 only")
    else:
        fail("Pico power path")

    # LM2901 supply (SMBJ33CA clamps up to 53.3 V; LM2901 abs max 36 V): a zener on CMP_VCC
    zs = [p for p in circuit.PARTS if p["symbol"] == "Device:D_Zener" and p["pins"]["1"] == "CMP_VCC" and p["pins"]["2"] == "GND"]
    r33 = P["R33"]
    if len(zs) == 1 and zs[0]["value"] == "BZT52C27" and r33["pins"] == {"1": "12V_SYS", "2": "CMP_VCC"} and r33["value"] == "680 0.5W":
        ok("LM2901 supply: 680 ohm + 27 V zener limit CMP_VCC below the 36 V abs max")
    else:
        fail("LM2901 supply is not limited by R33 680 ohm and a 27 V zener")

    check_single_parts()
    check_lock()
    check_values()
    check_cable()
    check_firmware_pins()


DIODES = {  # ref: (cathode net, anode net)
    "D2": ("12V_SYS", "VIN_A"), "D4": ("12V_SYS", "VIN_B"), "D6": ("VSYS", "5V"), "D11": ("SNS_A", "GND"), "D12": ("SNS_B", "GND"),
    "D13": ("SNS_RAIL", "GND"), "D14": ("SNS_5V", "GND"), "D15": ("K1_CLAMP", "K1_COIL"), "D16": ("K1_CLAMP", "K1_HI"),
    "D17": ("K2_CLAMP", "K2_COIL"), "D18": ("K2_CLAMP", "K2_HI"), "D20": ("IGN", "IGN_IN"), "D22": ("CMP_VCC", "GND"),
    "D23": ("COMMA_12V", "GND"), "D24": ("COIL_OR", "K1_HI"), "D25": ("COIL_OR", "K2_HI"), "D26": ("BUCK_EN", "OV_HOLD"),
    "D27": ("OV_VCC", "CMP_VCC"), "D28": ("OV_VCC", "5V"), "U9": ("VREF", "GND"),
    "LED2": ("LED2_K", "LED2_A"), "LED3": ("LED3_K", "5V"), "LED4": ("LED4_K", "HWOK_LED"),
    "LED5": ("LED5_K", "RELAY_1"), "LED6": ("LED6_K", "RELAY_2")}


ACTIVE = {  # parts whose type the design depends on (open collector, open drain, polarity, thresholds)
    "LMR51635XFDDCR": "U1", "TJA1082TT": "U3 U4 U5 U6", "TPS3430WDRCR": "U7", "LM2901B": "U8", "LM4040-2.5": "U9", "74LVC1G11": "U10",
    "74LVC08": "U11", "74LVC1G38": "U12 U13", "LM2903": "U14", "AO3400A": "Q1 Q2", "AO3401A": "Q4 Q5", "MMBT3904": "Q3",
    "BZT52C12": "D16 D18", "BZT52C27": "D22", "SMBJ33CA": "D1 D3", "SMBJ24A": "D23", "ESD2CAN24DBZRQ1": "D7 D8 D9 D10",
    "BAV21W": "D20", "1N4148W": "D15 D17 D24 D25 D26 D27 D28", "SS510 (100V 5A)": "D2 D4", "G6K-2F-Y DC5": "K1 K2",
    "3A slow-blow 32V 1206": "F1 F2", "2A slow-blow 63V 1206": "F3"}


RESISTORS = {  # both ends of every resistor that sets a level, a threshold or a default state
    "R20": "FR1_TXEN 3V3", "R21": "FR2_TXEN 3V3", "R22": "FR3_TXEN 3V3", "R23": "FR4_TXEN 3V3", "R30": "5V WD_SET1",
    "R31": "WD_SET1 GND", "R32": "WDO 3V3", "R33": "12V_SYS CMP_VCC", "R34": "CMP_VCC VREF",
    "R35": "WD_SET1 WD_SET1_RB", "R40": "VIN_A SNS_A", "R41": "SNS_A GND", "R42": "A_OK SNS_A", "R43": "A_OK 3V3",
    "R45": "VIN_B SNS_B", "R46": "SNS_B GND", "R47": "B_OK SNS_B", "R48": "B_OK 3V3", "R50": "12V_SYS SNS_RAIL",
    "R51": "SNS_RAIL GND", "R52": "RAIL_OK SNS_RAIL", "R53": "5V RAIL_OK", "R54": "RAIL_OK GND", "R55": "5V SNS_5V",
    "R56": "SNS_5V GND", "R57": "V5_OK SNS_5V", "R58": "5V V5_OK", "R59": "V5_OK GND", "R60": "HWOK HWOK_RB",
    "R61": "BGE_RQ GND", "R62": "RELAY_RQ_1 GND", "R63": "RELAY_RQ_2 GND", "R64": "WDI GND", "R70": "K1_T1 CAR1_M",
    "R71": "K1_T2 MOD1_P", "R72": "RELAY_1 Q1_G", "R73": "Q1_G GND", "R74": "K2_T1 CAR2_M", "R75": "K2_T2 MOD2_P",
    "R76": "RELAY_2 Q2_G", "R77": "Q2_G GND", "R78": "Q4_G 5V", "R79": "Q5_G 5V", "R80": "SBU1 GND",
    "R81": "IGN Q3_B", "R82": "Q3_B GND", "R83": "Q3_C SBU2", "R84": "IGN IGN_SENSE", "R85": "IGN_SENSE GND",
    "R86": "COIL_OR COIL_SENSE", "R87": "COIL_SENSE GND", "R88": "12V_SYS BUCK_EN", "R89": "BUCK_EN GND",
    "R90": "5V SNS_OV", "R91": "SNS_OV GND", "R92": "VREF OV_REF", "R93": "OV_REF OV_HOLD", "R94": "HWOK GND", "R98": "HWOK GND", "R99": "HWOK GND",
    "R95": "BGE_REQ BGE_RQ", "R100": "HWOK HWOK_L", "R96": "RELAY_REQ_1 RELAY_RQ_1", "R97": "RELAY_REQ_2 RELAY_RQ_2"}


def number(ref):
    """'53.6k 1%' -> 53600.0, '100nF 50V' -> 1e-07"""
    m = re.match(r"([\d.]+)\s*([pnumkM]?)", P[ref]["value"])
    return float(m[1]) * {"": 1, "p": 1e-12, "n": 1e-9, "u": 1e-6, "m": 1e-3, "k": 1e3, "M": 1e6}[m[2]]


LOCK = SCRIPTS / "circuit.lock.json"


def lock_data():
    import gen_fab
    return {"parts": {p["ref"]: [p["value"], p["symbol"], p["footprint"], p["lcsc"], p["pins"]] for p in circuit.PARTS},
            "order files": {"rotation": [list(x) for x in gen_fab.ROTATION], "centred": list(gen_fab.THT_CENTRE),
                            "shift": {k: list(v) for k, v in gen_fab.CPL_SHIFT.items()}, "sockets": repr(gen_fab.SOCKETS)}}


def lock_diff():
    import json
    old, new = (json.loads(LOCK.read_text()) if LOCK.exists() else {"parts": {}}), json.loads(json.dumps(lock_data()))
    out = []
    for ref in sorted(set(old["parts"]) | set(new["parts"])):
        a, b = old["parts"].get(ref), new["parts"].get(ref)
        if a is None or b is None:
            out.append(f"{ref} {'added' if a is None else 'removed'}")
        elif a != b:
            pins = [f"pin {k}: {a[4].get(k)} -> {b[4].get(k)}" for k in sorted(set(a[4]) | set(b[4])) if a[4].get(k) != b[4].get(k)]
            out.append(f"{ref} " + ", ".join([f"{x} -> {y}" for x, y in zip(a[:4], b[:4]) if x != y] + pins))
    if old.get("order files") != new["order files"]:
        out.append("rotations or positions for the order files")
    return out


def accept(reason):
    """Take the present circuit as the accepted one."""
    import datetime
    import json
    changes = lock_diff()
    print("\n".join(changes) or "nothing changed")
    if changes:
        history = json.loads(LOCK.read_text())["history"] if LOCK.exists() else []
        history.append({"date": str(datetime.date.today()), "reason": reason, "changes": len(changes)})
        LOCK.write_text(json.dumps({"history": history, **lock_data()}, indent=1) + "\n")
        print(f"accepted: {len(changes)} changes")


def check_lock():
    changes = lock_diff()
    for c in changes[:12]:
        fail(f"differs from the accepted circuit (circuit.lock.json): {c}")
    if not changes:
        ok(f"circuit equals the accepted one in circuit.lock.json ({len(circuit.PARTS)} parts)")


def five_volt_margins():
    """The 5 V output, its monitor and its cut-off against each other, every tolerance at its limit, -40 to 85 C.
    LMR51635 VFB +-1 %; LM4040 grade A +-0.75 %; offset and input current over temperature: LM2901B 5.5 mV, 50 nA,
    LM2901 and LM2903 15 mV, 500 nA (out of the pins); resistors: 0.1 % parts 25 ppm, others 100 ppm, over 65 C."""
    from itertools import product
    v = number
    tol = lambda r: (0.001 + 25e-6 * 65) if "0.1%" in P[r]["value"] else (0.01 + 100e-6 * 65)  # noqa: E731
    ends = lambda r: (v(r) * (1 - tol(r)), v(r) * (1 + tol(r)))  # noqa: E731
    vos, ib = (0.0055, 50e-9) if P["U8"]["value"] == "LM2901B" else (0.015, 500e-9)
    out = [0.8 * k * (1 + a / b) for k, a, b in product((0.99, 1.01), ends("R4"), ends("R5"))]
    on, off, trip = [], [], []
    for a, b, h, ref, o, i in product(ends("R55"), ends("R56"), ends("R57"), (2.5 * 0.9925, 2.5 * 1.0075), (-1, 1), (0, 1)):
        s = ref + o * vos
        on.append(a * (s / a + s / b + s / h - i * ib))
        off.append((s / a + s / b + s / (h + 6667) - i * ib) / (1 / a + 2 / 3 / (h + 6667)))
    for a, b, ref, o, i, j in product(ends("R90"), ends("R91"), (2.5 * 0.9925, 2.5 * 1.0075), (-1, 1), (0, 1), (0, 1)):
        s = ref + j * 1e-6 * v("R92") + o * 0.015  # two inputs on each node
        trip.append(a * (s / a + s / b - i * 1e-6))
    print(f"     5 V worst case: output {min(out):.3f}-{max(out):.3f} V, monitor on below {max(on):.3f}, off above {min(off):.3f}, "
          f"cut-off {min(trip):.3f}-{max(trip):.3f} V")
    return [("5 V output above the monitor's switch-on, V", min(out) - max(on), 0.02),
            ("monitor's switch-off above the transceivers' 4.729 V", min(off) - 4.729, 0.02),
            ("cut-off above the highest 5 V output, V", min(trip) - max(out), 0.05),
            ("cut-off below the 5.5 V limit, V", 5.5 - max(trip), 0.05), ("5 V output below 5.25 V", 5.25 - max(out), 0.05)]


def check_values():
    """What the values add up to. A changed value is only visible here: the netlist checks compare connections."""
    v = number
    div = lambda top, bottom: v(bottom) / (v(top) + v(bottom))  # noqa: E731

    def monitor(top, bottom, hyst, supply, high):
        """Rising and falling threshold of an LM2901 channel; its output is pulled to `high` volts through 6.7 k."""
        g = 1 / v(top) + 1 / v(bottom)
        up = 2.5 * (g + 1 / v(hyst)) * v(top)
        rh = v(hyst) + 6667
        down = (2.5 * (g + 1 / rh) - high / rh) * v(top) if supply != "5V" else 2.5 * (g + 1 / rh) / (1 / v(top) + 2 / 3 / rh)
        return up, down

    rail, five = monitor("R50", "R51", "R52", "12V", 3.33), monitor("R55", "R56", "R57", "5V", None)
    twd = 77.4 * v("C30") * 1e6 + 0.055  # TPS3430 equation 4
    limits = [
        ("5 V output", 0.8 / div("R4", "R5"), 5.00, 5.05), ("over-voltage trip", 2.5 / div("R90", "R91"), 5.25, 5.40),
        ("over-voltage filter, us", 1e6 * v("C42") / (1 / v("R90") + 1 / v("R91")), 0, 1.0),
        ("restart level after a trip", (0.85 + (2.5 - 0.85) * v("R93") / (v("R92") + v("R93"))) / div("R90", "R91"), 1.5, 3.0),
        ("12 V monitor on", rail[0], 10.2, 10.6), ("12 V monitor off", rail[1], 9.7, 10.1),
        ("5 V monitor on", five[0], 4.82, 4.90), ("5 V monitor off", five[1], 4.80, 4.88),
        ("input monitors equal the rail's", abs(div("R40", "R41") - div("R50", "R51")) + abs(div("R45", "R46") - div("R50", "R51")), 0, 1e-6),
        ("watchdog time, s", twd, 0.12, 0.145), ("SET1 with 5 V", 5 * div("R30", "R31"), 2.5, 3.5),
        ("EN at 12 V", 12 * div("R88", "R89"), 2.5, 6), ("EN at a 53.3 V clamp", 53.3 * div("R88", "R89"), 0, 30),
        ("reference current at 9 V, mA", (8 - 2.5) / v("R34") * 1e3, 0.2, 5), ("COIL_SENSE high", 4.35 * div("R86", "R87"), 2.3, 3.4),
        ("request at the gates", 3.3 * min(div("R95", "R61"), div("R96", "R62"), div("R97", "R63")), 2.3, 3.3),
        ("ignition sense at 9 V", 8.3 * div("R84", "R85"), 2.3, 3.3), ("relay gate resistors", max(v("R72"), v("R76")), 50, 220),
        ("upper switch pull-ups", max(v("R78"), v("R79")), 4700, 10000), ("HWOK pull-downs with R60", 1 / (1 / v("R94") + 1 / v("R98") + 1 / v("R99")) + v("R60"), 1000, 8200),
        ("weakest single HWOK pull-down", max(v("R94"), v("R98"), v("R99")), 1000, 10000),
        ("TXEN pull-ups", max(v(f"R{n}") for n in range(20, 24)), 4700, 10000)]
    limits += [(f"worst case: {n}", x, lo, 9.9) for n, x, lo in five_volt_margins()]
    limits += [("R80 with SBU1 driven to 5.25 V, W", 5.25 ** 2 / v("R80"), 0, 0.125)]
    # Supply of the monitors in a 35 V load dump (0.4 s, after the input diode): D22 has 25.65 V at the lowest. Its junction
    # starts at 70 C and may reach 150 C; thermal impedance about 200 C/W at 0.4 s (data sheet of C173421, figure 2)
    surge = (35 - 0.45 - 25.65) / v("R33")
    rating = 0.5 if "0.5W" in P["R33"]["value"] else 0.125
    limits += [("load dump: R33, share of its rating", surge ** 2 * v("R33") / rating, 0, 0.5),
               ("load dump: junction of D22, C", 70 + 200 * 25.65 * surge, 0, 145),
               ("supply of the monitors at 9.69 V, worst", 9.69 - v("R33") * 4.8e-3, 6.0, 9)]  # 4.5 V needed: 2.5 V input + 2 V
    # Fuses: J5 carries the comma on two contacts of 1.25 A, and a short in the comma cable must take F3 first, not the board.
    # Melting energy in A2s from the Bourns SF-1206S-2 table
    amps = {ref: v(ref) for ref in ("F1", "F2", "F3")}
    melt = {2.0: 0.339, 2.5: 0.605, 3.0: 0.933}
    limits += [("comma fuse against the contacts of J5, A", amps["F3"], 1.5, 2.5),
               ("comma fuse melts before the input fuses, ratio", min(melt[amps["F1"]], melt[amps["F2"]]) / melt[amps["F3"]], 2, 9)]
    before = len(failures)
    for name, x, lo, hi in limits:
        if not lo <= x <= hi:
            fail(f"value: {name} = {x:.4g}, allowed {lo} to {hi}")
    for value, refs in ACTIVE.items():
        for ref in refs.split():
            if P[ref]["value"] != value:
                fail(f"{ref} is {P[ref]['value']}, must be {value}")
    for ref, want in RESISTORS.items():
        if {pin(ref, 1), pin(ref, 2)} != set(want.split()):
            fail(f"{ref} is between {pin(ref, 1)} and {pin(ref, 2)}, expected {want}")
    for ref, want in DIODES.items():
        if (pin(ref, 1), pin(ref, 2)) != want:
            fail(f"{ref}: cathode, anode on {pin(ref, 1)}, {pin(ref, 2)}, expected {want}")
        if ref[0] == "D" and not P[ref]["symbol"].startswith("Device:D"):
            fail(f"{ref} is not a diode")
    # every combination of LCSC number, value and package was looked up (lcsc_verified.json)
    import json
    seen = {tuple(x) for x in json.loads((SCRIPTS / "lcsc_verified.json").read_text())["parts"]}
    for q in circuit.PARTS:
        if q["lcsc"] and (q["lcsc"], q["value"], q["footprint"].split(":")[-1]) not in seen:
            fail(f"{q['ref']}: {q['lcsc']} as {q['value']} in {q['footprint'].split(':')[-1]} is not in lcsc_verified.json")
    if len(failures) == before:
        ok(f"values: {len(limits)} voltages, times and levels in range, {len(DIODES)} diodes the right way round, LCSC numbers as looked up")


def check_fab():
    """fab/ equals a fresh export of the board: BOM, CPL and every gerber and drill file."""
    import zipfile
    import gen_fab
    before = len(failures)
    with tempfile.TemporaryDirectory() as t:
        fresh = pathlib.Path(t) / "fab"
        gen_fab.main(fresh, step=False)
        for n in ("v1.2_bom_jlcpcb.csv", "v1.2_cpl_jlcpcb.csv"):
            if (fresh / n).read_text().split() != (gen_fab.OUT / n).read_text().split():  # git may change the line ends
                fail(f"fab/{n} is not what the board gives: run gen_fab.py")
        a, b = (zipfile.ZipFile(d / "v1.2_gerbers.zip") for d in (fresh, gen_fab.OUT))

        def body(z, n):
            # dates and the KiCad build ("9.0.8" in the container, "9.0.8+dfsg-1" in Debian) are no difference
            return [x for x in z.read(n).decode(errors="replace").splitlines()
                    if not re.match(r"%TF\.(CreationDate|GenerationSoftware)|G04 Created|; DRILL file|; #@! TF\.(CreationDate|GenerationSoftware)", x)]

        loose = gen_fab.OUT / "gerbers"
        for n in a.namelist() if loose.is_dir() else []:
            if not (loose / n).exists() or (loose / n).read_bytes() != b.read(n):
                fail(f"fab/gerbers/{n} is not the file in the zip")
        if sorted(a.namelist()) != sorted(b.namelist()):
            fail("fab/v1.2_gerbers.zip holds other files than a fresh export")
        else:
            for n in a.namelist():
                if body(a, n) != body(b, n):
                    fail(f"fab/v1.2_gerbers.zip: {n} is not what the board gives")
    if len(failures) == before:
        ok("fab/: BOM, CPL, gerbers and drill files equal a fresh export of the board")


def check_cable():
    """hardware/cable.json (the car-side cable) against the connectors in circuit.py."""
    cab = json.loads((HW / "cable.json").read_text())
    bad = []
    for ref, c in cab["connectors"].items():
        for num, d in c["pins"].items():
            if pin(ref, num) != d["net"]:
                bad.append(f"{ref}.{num} is {pin(ref, num)} on the board, cable.json says {d['net']}")
    # FlexRay: plug A is the module side, plug B the car side; car pin 8 is minus, 9 is plus
    for num, d in cab["connectors"]["J1"]["pins"].items():
        side, car_pin = d["from"][0], d["from"][1:]
        if d["net"] != f"{'MOD1' if side == 'A' else 'CAR1'}_{'M' if car_pin == '8' else 'P'}":
            bad.append(f"J1.{num} net {d['net']} does not fit {d['from']}")
    # branches: the car pin each wire comes from must carry the signal the board expects
    for ref, num, car_pin, net in (("J2", "3", "7", "KCAN_L"), ("J2", "4", "20", "KCAN_H"), ("J6", "3", "3", "IGN_IN")):
        if cab["connectors"][ref]["pins"][num]["from"] != "A" + car_pin or pin(ref, num) != net:
            bad.append(f"{ref}.{num} must be {net} from car pin {car_pin}")
    for ref in ("J2", "J6"):
        if pin(ref, 1) != "GND":
            bad.append(f"{ref}.1 must be GND")
    # J2 and J6 must be different housings, so that the two power plugs cannot be swapped
    if len(P["J6"]["pins"]) != 3 or len(P["J2"]["pins"]) != 4 or P["J6"]["lcsc"] == P["J2"]["lcsc"]:
        bad.append("J6 must be the 3-way and J2 the 4-way header")
    for b in bad:
        fail("cable: " + b)
    if not bad:
        ok("cable.json agrees with circuit.py")


CAN_NETS = {  # exact lists, as SAFETY_NETS: our own CAN link to the comma (draft 6, REQ-29)
    "CAN_TXD": "U2.1 U15.1 R101.1", "CAN_RXD": "U2.2 U15.4",
    "CCAN_H": "U15.7 R102.1 JP4.1", "CCAN_L": "U15.6 R102.2 JP3.1",
    "CAN1_H": "J5.A11 JP4.2", "CAN1_L": "J5.A10 JP3.2", "AUX_H": "J3.4 JP4.3", "AUX_L": "J3.1 JP3.3",
    "KCAN_H": "J2.4 J5.A2", "KCAN_L": "J2.3 J5.A3",
}


def check_can_link():
    """The CAN link to the comma: right contacts, silent without firmware, never on a bus of the car.
    comma's sheet (hardware/harness/OBD-C.sch.pdf): CAN1 = A11/A10, CAN2 = B2/B3, CAN3 = B11/B10. The panda's bus 1 is on CAN1,
    or on CAN3 when the software sets obd_can_routing (off by default; those contacts are not reachable, see circuit.py). CAN2 is forwarded to CAN0 = K-CAN by the panda, so nothing of ours may be there."""
    before = len(failures)
    for net, want in CAN_NETS.items():
        got = {".".join(m) for m in NETS.get(net, []) if m[0][0] != "#"}
        if got != set(want.split()):
            fail(f"{net}: {sorted(got)}, expected {want}")
    u = P.get("U15", {"pins": {}, "value": ""})
    if [u["pins"].get(str(i)) for i in range(1, 9)] != ["CAN_TXD", "GND", "5V", "CAN_RXD", "3V3", "CCAN_L", "CCAN_H", "GND"] or "V" not in u["value"][8:]:
        fail("U15: pins or type (needs the V type, with VIO for 3.3 V logic)")
    for n in ("B2", "B3"):
        if not pin("J5", n).startswith("NC_"):
            fail(f"J5 {n} (CAN2) is connected: the comma forwards that bus to the car's K-CAN")
    if [r["value"] for r in resistors_between("CAN_TXD", "3V3")] != ["4.7k"]:
        fail("CAN_TXD needs its 4.7k pull-up: without it an empty Pico could hold the bus")
    if [r["value"] for r in resistors_between("CCAN_H", "CCAN_L")] != ["120 0.25W"]:
        fail("the CAN link needs one 120 ohm termination")
    for rail in ("5V", "3V3"):
        if not any(q["block"] == "Connectors" and q["symbol"] == "Device:C" and set(q["pins"].values()) == {rail, "GND"} for q in circuit.PARTS):
            fail(f"U15: no capacitor from {rail} to ground")
    if len(failures) == before:
        ok("CAN link to the comma: on CAN1, not on CAN2; TXD pulled up; terminated; J3's AUX pins separate")


def check_firmware_pins():
    main_c = FIRMWARE / "src/main.c"
    if not main_c.exists():
        print("skip firmware pin check: set PICO_FLEXRAY_DIR to a clone of smnogar/pico-flexray")
        return
    r = run(["git", "-C", str(FIRMWARE), "show", "origin/fix-dropouts:src/main.c"])
    text = r.stdout if r.returncode == 0 else main_c.read_text()
    defines = dict(re.findall(r"#define\s+(\w+_PIN|RELAY_FR_\d_\d)\s+(\d+)", text))
    sym = sexp.lib_symbol("MCU_Module:RaspberryPi_Pico")
    gpio_of = {}
    for _u, num, name, *_ in sexp.pins(sym):
        m = re.match(r"GPIO(\d+)", name)
        if m:
            gpio_of[num] = int(m.group(1))
    net_gpio = {}
    for num, net in P["U2"]["pins"].items():
        if num in gpio_of:
            net_gpio[net] = gpio_of[num]
    expect = {"BGE_PIN": "BGE_REQ", "STBN_PIN": "STBN", "RELAY_FR_1_2": "RELAY_REQ_1", "RELAY_FR_3_4": "RELAY_REQ_2",
              "LED_PIN": "LED2_A"}
    for i in range(1, 5):
        for sig in ("TXD", "TXEN", "RXD"):
            expect[f"{sig}_FR_{i}_PIN"] = f"FR{i}_{sig}"
    bad = 0
    for d, net in expect.items():
        if d not in defines:
            print(f"     firmware has no {d}")
            continue
        if net_gpio.get(net) != int(defines[d]):
            bad += 1
            fail(f"firmware {d}={defines[d]} but board puts {net} on GPIO {net_gpio.get(net)}")
    if not bad:
        ok(f"Pico pins match smnogar/pico-flexray fix-dropouts ({len(expect)} signals)")


# What each text printed at a connector promises: text -> (reference it must stand next to, nets that must be on it)
SILK = {
    "F": {"J1 LINK1": ("J1", "CAR1_P MOD1_P"), "J3 LINK2+AUX": ("J3", "CAR2_P MOD2_P AUX_H"), "J2 12V A": ("J2", "VIN_A_RAW"),
          "J6 12V B+IGN": ("J6", "VIN_B_RAW IGN_IN"), "LISTEN ONLY": ("JP2", "RAIL_OK GND"), "CAP ON =": ("JP2", "RAIL_OK GND"),
          "JP1 KEEP": ("JP1", "WDO RUN"), "CLOSED": ("JP1", "WDO RUN"), "OBD-C  NOT USB!": ("J5", "COMMA_12V"), "FlexRay v1.2-d6  2026-12": None, "S/N:": None,
          "RESEARCH ONLY - NOT ASIL": None, "COMMA CAN": ("JP3 JP4", "CCAN_H CCAN_L"), "J3 AUX": ("JP3 JP4", "AUX_H AUX_L")},
    "B": {"J1 LINK 1": ("J1", "CAR1_P MOD1_P"), "J3 LINK 2 + AUX": ("J3", "CAR2_P MOD2_P AUX_H"),
          "J2 POWER A + CAN": ("J2", "VIN_A_RAW KCAN_H"), "J6 POWER B + IGN": ("J6", "VIN_B_RAW IGN_IN"),
          **{t: ("J1", n) for t, n in (("MOD1", "MOD1_P MOD1_M"), ("CAR1", "CAR1_P CAR1_M"), ("LINK1 P", "MOD1_P CAR1_P"), ("LINK1 M", "MOD1_M CAR1_M"))},
          **{t: ("J3", n) for t, n in (("MOD2", "MOD2_P MOD2_M"), ("CAR2", "CAR2_P CAR2_M"), ("LINK2 P", "MOD2_P CAR2_P"), ("LINK2 M", "MOD2_M CAR2_M"),
                                       ("AUX  H  L", "AUX_H AUX_L"))},
          **{t: ("J2", n) for t, n in (("CAN H", "KCAN_H"), ("CAN L", "KCAN_L"), ("+12V A", "VIN_A_RAW"), ("GND A", "GND"))},
          **{t: ("J6", n) for t, n in (("IGN", "IGN_IN"), ("+12V B", "VIN_B_RAW"), ("GND B", "GND"))}}}
# Labels at single pins: text -> (connector, axis, pins). The text must be in line with these pins and no other (draft 4:
# the old label on the back named the rows for the columns).
PIN_LABELS = {"MOD1": ("J1", "x", "1 2"), "CAR1": ("J1", "x", "3 4"), "LINK1 P": ("J1", "y", "2 4"), "LINK1 M": ("J1", "y", "1 3"),
              "MOD2": ("J3", "x", "1 2 3"), "CAR2": ("J3", "x", "4 5 6"), "LINK2 P": ("J3", "y", "3 6"), "LINK2 M": ("J3", "y", "2 5"),
              "AUX  H  L": ("J3", "y", "1 4"), "CAN H": ("J2", "y", "4"), "CAN L": ("J2", "y", "3"), "+12V A": ("J2", "y", "2"),
              "GND A": ("J2", "y", "1"), "IGN": ("J6", "y", "3"), "+12V B": ("J6", "y", "2"), "GND B": ("J6", "y", "1")}


def check_footprints():
    """Pads on the board equal the KiCad library: place, size, shape, drill, and the mask and paste openings. Without this a
    pad without solder mask opening or a hole that is too small passes, because the order files are made from the board."""
    code = """
import json, math, sys
import pcbnew
import circuit
import gen_pcb
b = pcbnew.LoadBoard(sys.argv[1])
want = {p['ref']: p['footprint'] for p in circuit.PARTS}
KEEP = [pcbnew.F_Cu, pcbnew.B_Cu, pcbnew.F_Mask, pcbnew.B_Mask, pcbnew.F_Paste, pcbnew.B_Paste]
def pads(f):
    a, out = math.radians(f.GetOrientationDegrees()), []
    for p in f.Pads():
        d = p.GetPosition() - f.GetPosition()
        um = [d.x * math.cos(a) - d.y * math.sin(a), d.x * math.sin(a) + d.y * math.cos(a), p.GetSize().x, p.GetSize().y,
              p.GetDrillSize().x, p.GetDrillSize().y]
        out.append((p.GetNumber(), p.GetAttribute(), p.GetShape(), tuple(p.IsOnLayer(la) for la in KEEP),
                    round(p.GetOrientationDegrees() - f.GetOrientationDegrees()) % 180, tuple(round(v / 1000) for v in um)))
    return sorted(out)
bad = []
for f in b.GetFootprints():
    lib = gen_pcb.load_fp(want[f.GetReference()])
    x, y = pads(f), pads(lib)
    if len(x) != len(y) or any(p[:5] != q[:5] or any(abs(m - n) > 5 for m, n in zip(p[5], q[5])) for p, q in zip(x, y)):
        bad.append(f.GetReference())
print(json.dumps([len(list(b.GetFootprints())), bad]))
"""
    r = subprocess.run([sys.executable, "-c", code, str(PCB)], capture_output=True, text=True, timeout=600, cwd=SCRIPTS)
    if not r.stdout.strip():
        return fail("PCB: footprint comparison did not run: " + r.stderr[-200:])
    count, bad = __import__("json").loads(r.stdout.strip().splitlines()[-1])
    if bad:
        fail(f"PCB: pads, holes, mask or paste differ from the KiCad library: {bad}")
    else:
        ok(f"PCB: pads, holes, mask and paste of all {count} footprints equal the KiCad library")


def check_plane_and_text():
    code = """
import pcbnew, json, sys
b = pcbnew.LoadBoard(sys.argv[1])
plane = sum(z.GetFilledPolysList(pcbnew.In1_Cu).Area() for z in b.Zones() if z.GetNetname() == 'GND' and not z.GetIsRuleArea() and z.IsOnLayer(pcbnew.In1_Cu))
e = b.GetBoardEdgesBoundingBox()
texts = [[d.GetText(), 'F' if d.GetLayer() == pcbnew.F_SilkS else 'B', d.GetPosition().x, d.GetPosition().y]
         for d in b.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT) and d.GetLayer() in (pcbnew.F_SilkS, pcbnew.B_SilkS)]
near = {}
for f in b.GetFootprints():
    if f.GetReference() in ('J1', 'J2', 'J3', 'J5', 'J6', 'JP1', 'JP2', 'JP3', 'JP4'):
        ps = [p.GetPosition() for p in f.Pads() if p.GetNumber()]
        near[f.GetReference()] = [sum(p.x for p in ps) / len(ps), sum(p.y for p in ps) / len(ps)]
print(json.dumps([plane / (e.GetWidth() * e.GetHeight()), texts, near]))
"""
    r = run([sys.executable, "-c", code, str(PCB)])
    share, texts, near = __import__("json").loads(r.stdout.strip().splitlines()[-1])
    before = len(failures)
    if share < 0.85:
        fail(f"PCB: the ground plane on In1 covers only {share:.0%} of the board")
    want = {(side, t) for side, d in SILK.items() for t in d}
    have = {(side, t) for t, side, _x, _y in texts}
    if have != want:
        fail(f"PCB: silkscreen texts: unexpected {sorted(have - want)}, missing {sorted(want - have)}")
    for t, side, x, y in texts:
        rule = SILK[side].get(t)
        if rule:
            closest = min(near, key=lambda q: (near[q][0] - x) ** 2 + (near[q][1] - y) ** 2)
            nets = {n for q in rule[0].split() for n in P[q]["pins"].values()}
            if closest not in rule[0].split() or not set(rule[1].split()) <= nets:
                fail(f"PCB: the text '{t}' stands next to {closest}, belongs to {rule[0]} with {rule[1]}")
    if len(failures) == before:
        ok(f"PCB: solid ground plane on In1 ({share:.0%}), {len(texts)} printed texts stand at the right connectors")


DRC_ALLOWED = {"silk_overlap", "silk_over_copper", "silk_edge_clearance", "starved_thermal"}


def check_pcb(tmp):
    if not PCB.exists():
        print("skip PCB checks: no v1.2.kicad_pcb")
        return
    # pad nets on the PCB equal circuit.py (run in a separate process: pcbnew is heavy)
    code = (
        "import pcbnew,json,sys;b=pcbnew.LoadBoard(sys.argv[1]);"
        "print(json.dumps([[[f.GetReference(),p.GetNumber(),p.GetNetname()] for f in b.GetFootprints() for p in f.Pads()],"
        "{f.GetReference():[f.GetValue(),str(f.GetFPID().GetLibItemName()),f.GetFieldText('LCSC') if f.HasField('LCSC') else ''] for f in b.GetFootprints()}]))"
    )
    r = run([sys.executable, "-c", code, str(PCB)])
    pads, comps = __import__("json").loads(r.stdout.strip().splitlines()[-1])
    same_parts("PCB", comps)
    got = {(ref, num): net for ref, num, net in pads if num}
    bad = 0
    for p in circuit.PARTS:
        if p["ref"].startswith("#"):
            continue
        for num, net in p["pins"].items():
            want = "" if net.startswith("NC_") else net
            have = got.get((p["ref"], num))
            if have is None:
                bad += 1
                fail(f"PCB: {p['ref']} pad {num} missing")
            elif have != want and not (want == "" and have.startswith("unconnected")):
                bad += 1
                fail(f"PCB: {p['ref']} pad {num} is on '{have}', circuit.py says '{want}'")
    if not bad:
        ok("PCB: every pad on the net circuit.py gives it")
    check_plane_and_text()
    check_footprints()
    # no via may sit in an SMD pad (solder wicking), except the deliberate exposed-pad via of U7
    code2 = (
        "import pcbnew,sys;b=pcbnew.LoadBoard(sys.argv[1]);"
        "pads=[(f.GetReference(),p) for f in b.GetFootprints() for p in f.Pads() if p.GetAttribute()==pcbnew.PAD_ATTRIB_SMD];"
        "bad=[];"
        "[bad.append(r+'.'+p.GetNumber()) for v in b.GetTracks() if isinstance(v,pcbnew.PCB_VIA) "
        "for r,p in pads if p.IsOnLayer(pcbnew.F_Cu) and p.HitTest(v.GetPosition()) and r!='U7'];"
        "print(' '.join(sorted(set(bad))))"
    )
    r2 = run([sys.executable, "-c", code2, str(PCB)])
    inpad = r2.stdout.strip().splitlines()[-1] if r2.stdout.strip() else ""
    if inpad:
        fail(f"PCB: vias inside SMD pads: {inpad[:300]}")
    else:
        ok("PCB: no via inside an SMD pad (except U7's exposed-pad via)")
    # The router's neck-down fallback can lay a power net at 0.15 mm, and KiCad DRC does not treat a net-class width as a minimum. Any unlocked track longer than 1 mm that is narrower than its
    # net class fails. Locked hand routes are deliberate (for example the 0.2 mm SBU2 channel).
    # The router may also lay copper in the buck area: list foreign copper there.
    r3 = run([sys.executable, str(SCRIPTS / "pcb_checks.py"), str(PCB)])
    narrow, foreign, gates, (hole_count, holes), screws, stale = __import__("json").loads(r3.stdout.strip().splitlines()[-1])
    if gates:
        fail(f"PCB: one broken track or via of HWOK leaves these gates floating: {gates[:4]}")
    else:
        ok("PCB: no single broken track or via of HWOK leaves a relay gate floating")
    if stale:
        fail(f"PCB: copper pours are not filled with the project's rules: {stale}")
    else:
        ok("PCB: copper pours equal a fresh fill with the project's rules")
    if screws:
        fail(f"PCB: copper under a mounting screw: {screws}")
    else:
        ok("PCB: only ground under the four mounting screws (7 mm)")
    if holes or hole_count < 400:
        fail(f"PCB: holes or slots closer than 0.25 mm, of {hole_count}: {holes[:6]}")
    else:
        ok(f"PCB: all {hole_count} holes and slots at least 0.25 mm apart")
    if narrow:
        fail(f"PCB: tracks narrower than their net class (net: mm): {narrow}")
    else:
        ok("PCB: every unlocked track over 1 mm is at least its net-class width")
    if foreign:
        fail(f"PCB: foreign copper in the buck keepout areas: {foreign}")
    else:
        ok("PCB: no foreign copper in the buck keepout areas")
    rpt = tmp / "drc.txt"
    run(["kicad-cli", "pcb", "drc", "-o", str(rpt), str(PCB)])
    text = rpt.read_text()
    kinds = re.findall(r"^\[(\w+)\]", text, re.M)
    unconnected = re.search(r"Found (\d+) unconnected", text)
    errors = sorted({k for k in kinds if k not in DRC_ALLOWED})
    if errors or (unconnected and unconnected.group(1) != "0"):
        fail(f"PCB DRC: {errors} unconnected={unconnected.group(1) if unconnected else '?'}")
    else:
        warn = {k: kinds.count(k) for k in sorted(set(kinds))}
        ok(f"PCB DRC: no electrical violations, 0 unconnected (cosmetic/warnings: {warn})")


if __name__ == "__main__":
    if "--accept" in sys.argv:
        sys.exit(accept(sys.argv[sys.argv.index("--accept") + 1]))
    with tempfile.TemporaryDirectory() as t:
        t = pathlib.Path(t)
        check_erc(t)
        check_netlist(t)
        check_drawing()
        check_pcb(t)
    check_rules()
    if "--fab" in sys.argv:
        check_fab()
    print()
    print(f"{len(failures)} failure(s)")
    sys.exit(1 if failures else 0)
