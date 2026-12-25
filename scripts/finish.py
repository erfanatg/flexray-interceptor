#!/usr/bin/env python3
"""Silkscreen clean-up and labels for the routed board v1.2, then refill zones and save.

Run after route.py. Keeps reference designators only where a person needs them on the bench
(connectors, test points, jumpers, LEDs, ICs), adds connector labels and a warning text.
"""
import math
import pathlib

import pcbnew

import gen_pcb

HW = pathlib.Path(__file__).resolve().parent.parent / "hardware"
PCB = HW / "v1.2.kicad_pcb"
KEEP = ("J", "TP", "JP", "LED", "U", "K", "F", "H")


def mm(v):
    return pcbnew.FromMM(v)


def text(board, s, x, y, size=1.0, rot=0, layer=pcbnew.F_SilkS):
    t = pcbnew.PCB_TEXT(board)
    t.SetText(s)
    t.SetPosition(pcbnew.VECTOR2I(mm(x), mm(y)))
    t.SetTextSize(pcbnew.VECTOR2I(mm(size), mm(size)))
    t.SetTextThickness(mm(size * 0.15))
    t.SetTextAngleDegrees(rot)
    t.SetLayer(layer)
    board.Add(t)
    return t


# Connector names go on the back: on the front they would run over the input fuses and diodes
BACK_LABELS = [  # drawn mirrored; MOD and CAR are the columns, P and M the rows
    ("MOD1", 9.5, 10.0, 1.0, 90), ("CAR1", 12.5, 10.0, 1.0, 90), ("LINK1 P", 16.8, 13.0, 1.0, 0), ("LINK1 M", 16.8, 16.0, 1.0, 0),
    ("MOD2", 9.5, 28.0, 1.0, 90), ("CAR2", 12.5, 28.0, 1.0, 90), ("LINK2 P", 16.8, 31.0, 1.0, 0), ("LINK2 M", 16.8, 34.0, 1.0, 0),
    ("AUX  H  L", 17.6, 37.0, 1.0, 0), ("CAN H", 14.5, 51.0, 1.0, 0), ("CAN L", 14.5, 54.0, 1.0, 0), ("+12V A", 14.5, 57.0, 1.0, 0),
    ("GND A", 14.5, 60.0, 1.0, 0), ("IGN", 14.5, 76.0, 1.0, 0), ("+12V B", 14.5, 79.0, 1.0, 0), ("GND B", 14.5, 82.0, 1.0, 0),
    ("J1 LINK 1", 13.0, 19.2, 1.0, 0), ("J3 LINK 2 + AUX", 14.0, 40.2, 1.0, 0), ("J2 POWER A + CAN", 16.0, 63.6, 1.0, 0),
    ("J6 POWER B + IGN", 16.0, 85.6, 1.0, 0),
]
# On the front the footprints' own names sit off the board edge: short names right of the pads instead
FRONT_NAMED = ("J1", "J2", "J3", "J6")
FRONT_NAMES = [("J1 LINK1", 11.5, 8.0, 1.0, 0), ("J3 LINK2+AUX", 8.0, 25.9, 1.0, 0),
               ("J2 12V A", 12.1, 54.5, 1.0, 90), ("J6 12V B+IGN", 12.1, 75.0, 1.0, 90)]
LABELS = [  # text, x, y, size, rotation
    ("OBD-C  NOT USB!", 44.0, 97.7, 1.0, 0), ("COMMA CAN", 76.3, 90.3, 1.0, 0), ("J3 AUX", 63.4, 87.1, 1.0, 0),
    ("FlexRay v1.2-d6  2026-12", 57.0, 21.5, 1.0, 0), ("S/N:", 50.5, 23.4, 1.0, 0),
    ("RESEARCH ONLY - NOT ASIL", 80.0, 98.6, 1.0, 0),
]


# Reference names that would land on a neighbour: ref -> offset from the part, mm
REF_OFFSET = {**{f"TP{n}": (2.9, 0.0) for n in range(30, 38)}, "F1": (4.3, -1.6), "F2": (4.3, -1.6), "F3": (0.0, 3.4), "U12": (4.0, 1.7), "U13": (4.0, 1.7)}
REF_OFFSET |= {"TP18": (0.0, 1.8), "TP20": (0.0, -1.6), "TP21": (0.0, -1.6)}
# The row of test points along the edge: names turned, a horizontal name is wider than the distance to the next point
REF_TURNED = {f"TP{n}": (0.0, 3.1) for n in (19, 13, 14, 15, 16, 17)}
NO_REF = {"JP1", "JP2", "JP3", "JP4"}  # their function is printed instead


def drop_crumbs(board):
    """Delete zero-length leftovers of the router and of trim_stubs."""
    for t in list(board.GetTracks()):
        if not isinstance(t, pcbnew.PCB_VIA) and t.GetLength() < 1000:  # < 1 um (exact 0 missed one)
            board.Delete(t)


def split_tees(board):
    """Give every T-joint a node: where a track ends on the middle of another one, split that one in two.
    KiCad otherwise reports short branches from wide tracks as dangling."""
    tracks = [t for t in board.GetTracks() if not isinstance(t, pcbnew.PCB_VIA)]
    ends = {(t.GetNetCode(), t.GetLayer(), q.x, q.y) for t in tracks for q in (t.GetStart(), t.GetEnd())}
    count = 0
    while tracks:
        t = tracks.pop()
        a, b = t.GetStart(), t.GetEnd()
        a, b = (a.x, a.y), (b.x, b.y)
        n = math.dist(a, b)
        for net, layer, x, y in ends:
            if net != t.GetNetCode() or layer != t.GetLayer() or min(math.dist(a, (x, y)), math.dist(b, (x, y))) < mm(0.05):
                continue
            if abs((b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0])) / n < mm(0.01) \
                    and math.dist(a, (x, y)) < n and math.dist(b, (x, y)) < n:
                other = pcbnew.Cast_to_PCB_TRACK(t.Duplicate())
                t.SetEnd(pcbnew.VECTOR2I(x, y))
                other.SetStart(pcbnew.VECTOR2I(x, y))
                board.Add(other)
                tracks += [t, other]
                count += 1
                break
    print(f"T-joints split: {count}")


def trim_stubs(board):
    """Cut a hand-drawn track back to the last point where the router joined it (it may join before the free end)."""
    def xy(q):
        return q.x, q.y

    tracks = [t for t in board.GetTracks() if not isinstance(t, pcbnew.PCB_VIA)]
    vias = [v for v in board.GetTracks() if isinstance(v, pcbnew.PCB_VIA)]
    for i, t in enumerate(tracks):
        if not t.IsLocked() or t.GetNetname() in {"GND", *(n for n, _ in gen_pcb.BUCK_ZONES)}:  # those lie in pours
            continue
        net, layer = t.GetNetname(), t.GetLayer()
        near = [q for k, o in enumerate(tracks) if k != i and o.GetNetname() == net and o.GetLayer() == layer
                for q in (o.GetStart(), o.GetEnd())]
        near += [v.GetPosition() for v in vias if v.GetNetname() == net]
        for free, setter in ((t.GetStart(), t.SetStart), (t.GetEnd(), t.SetEnd)):
            free = pcbnew.VECTOR2I(free.x, free.y)  # a copy: the setter changes the original
            if any((q - free).EuclideanNorm() < mm(0.1) for q in near) or any(
                    p.GetNetname() == net and p.IsOnLayer(layer) and p.HitTest(free)
                    for f in board.GetFootprints() for p in f.Pads()):
                continue
            joints = [q for q in near if t.HitTest(q)]
            if joints:
                best = min(joints, key=lambda q: (q - free).EuclideanNorm())
                cut = pcbnew.ToMM((best - free).EuclideanNorm())
                setter(best)
                print(f"trimmed {net} stub at {[round(pcbnew.ToMM(c), 2) for c in xy(free)]} by {cut:.2f} mm")


def stitch(board, pitch=5.0, ring=0.45):
    """GND vias on a grid wherever F.Cu, In2.Cu and B.Cu are all ground pour."""
    zones = [z for z in board.Zones() if not z.GetIsRuleArea() and z.GetNetname() == "GND"]
    rule_areas = [z for z in board.Zones() if z.GetIsRuleArea()]
    for fp in board.GetFootprints():
        rule_areas += [z for z in fp.Zones() if z.GetIsRuleArea()]
    by_layer = {}
    for z in zones:
        by_layer.setdefault(z.GetLayer(), []).append(z)
    layers = (pcbnew.F_Cu, pcbnew.In2_Cu, pcbnew.B_Cu)
    gnd = board.FindNet("GND")
    holes = [fp.GetPosition() for fp in board.GetFootprints() if fp.GetReference().startswith("H")]
    vias = [t.GetPosition() for t in board.GetTracks() if isinstance(t, pcbnew.PCB_VIA)]
    pads = [p for fp in board.GetFootprints() for p in fp.Pads()]
    count = 0

    def add(x, y):
        nonlocal count
        pts = [(x, y)] + [(x + ring * math.cos(a * math.pi / 4), y + ring * math.sin(a * math.pi / 4)) for a in range(8)]
        ok = all(any(z.HitTestFilledArea(l, pcbnew.VECTOR2I(mm(px), mm(py))) for z in by_layer.get(l, []))
                 for l in layers for px, py in pts)
        c = pcbnew.VECTOR2I(mm(x), mm(y))
        if ok and any(z.Outline().Contains(c) or z.Outline().Collide(c, mm(0.5)) for z in rule_areas):
            ok = False  # never inside a keepout
        if ok and any(p.HitTest(c, mm(ring + 0.2)) for p in pads):
            ok = False  # never in or touching a pad (solder wicking)
        if ok and all((c - h).EuclideanNorm() > mm(4.5) for h in holes) \
                and all((c - v).EuclideanNorm() > mm(1.5) for v in vias):
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(c)
            v.SetWidth(mm(0.6))
            v.SetDrill(mm(0.3))
            v.SetNet(gnd)
            board.Add(v)
            vias.append(c)
            count += 1
            return True
        return False

    y = pitch / 2
    while y < gnd_h(board):
        x = pitch / 2
        while x < gnd_w(board):
            add(x, y)
            x += pitch
        y += pitch
    print(f"stitching vias: {count}")
    # a piece of pour that no grid point hit gets one via of its own
    for z in zones:
        for layer in z.GetLayerSet().Seq():
            polys = z.GetFilledPolysList(layer)
            for i in range(polys.OutlineCount()):
                piece = pcbnew.SHAPE_POLY_SET()
                piece.AddOutline(polys.Outline(i))
                if any(t.GetNetname() == "GND" and piece.Collide(t.GetPosition(), 0)
                       for t in board.GetTracks() if isinstance(t, pcbnew.PCB_VIA)):
                    continue
                bb = piece.BBox()
                spots = [(pcbnew.ToMM(bb.GetX()) + 0.5 * a, pcbnew.ToMM(bb.GetY()) + 0.5 * b)
                         for a in range(1, int(pcbnew.ToMM(bb.GetWidth()) * 2)) for b in range(1, int(pcbnew.ToMM(bb.GetHeight()) * 2))]
                done = next((s for s in spots if piece.Collide(pcbnew.VECTOR2I(mm(s[0]), mm(s[1])), 0) and add(*s)), None)
                print(f"loose ground piece on {board.GetLayerName(layer)} near {pcbnew.ToMM(bb.GetX()):.1f}, "
                      f"{pcbnew.ToMM(bb.GetY()):.1f}, {piece.Area() / 1e12:.1f} mm2: {'via at %.1f, %.1f' % done if done else 'no room for a via'}")


def gnd_w(board):
    return pcbnew.ToMM(board.GetBoardEdgesBoundingBox().GetRight())


def gnd_h(board):
    return pcbnew.ToMM(board.GetBoardEdgesBoundingBox().GetBottom())


def draw_labels(board, positions):
    for t in [d for d in board.GetDrawings() if isinstance(d, pcbnew.PCB_TEXT)]:
        board.Remove(t)  # idempotent: remove labels from an earlier run
    for s, x, y, size, rot in LABELS + FRONT_NAMES:
        text(board, s, x, y, size, rot)
    for s, x, y, size, rot in BACK_LABELS:
        t = text(board, s, x, y, size, rot, pcbnew.B_SilkS)
        t.SetMirrored(True)
    for ref, label, dx, dy in (("JP1", "JP1 KEEP", 0.9, 2.5), ("JP1", "CLOSED", 0.9, 4.0), ("JP2", "CAP ON =", -4.9, 0.6), ("JP2", "LISTEN ONLY", -6.3, 2.2)):  # jumper functions next to them
        c = positions[ref]
        text(board, label, pcbnew.ToMM(c.x) + dx, pcbnew.ToMM(c.y) + dy, 1.0)


def main():
    board = pcbnew.LoadBoard(str(PCB))
    board.GetDesignSettings().m_TrackMinWidth = mm(0.1)  # same as gen_pcb.py (JLCPCB minimum 0.09 mm)
    drop_crumbs(board)
    split_tees(board)
    trim_stubs(board)
    drop_crumbs(board)  # trimming can leave a piece of length 0
    positions = {}
    for fp in board.GetFootprints():
        positions[fp.GetReference()] = fp.GetPosition()
        ref = fp.Reference()
        # H: mounting holes; U2: the Pico's reference would sit on the board edge
        keep = ref.GetText().startswith(KEEP) and not ref.GetText().startswith(("H", "FID")) and ref.GetText() != "U2" \
            and ref.GetText() not in FRONT_NAMED
        ref.SetVisible(keep)
        ref.SetTextSize(pcbnew.VECTOR2I(mm(1.0), mm(1.0)))  # JLCPCB prints 1.0 mm / 0.15 mm lines and up
        ref.SetTextThickness(mm(0.15))
        if ref.GetText() in NO_REF:
            ref.SetVisible(False)
        if ref.GetText() in REF_TURNED:
            dx, dy = REF_TURNED[ref.GetText()]
            ref.SetTextAngleDegrees(90)
            ref.SetPosition(fp.GetPosition() + pcbnew.VECTOR2I(mm(dx), mm(dy)))
        if ref.GetText() in REF_OFFSET:
            dx, dy = REF_OFFSET[ref.GetText()]
            ref.SetPosition(fp.GetPosition() + pcbnew.VECTOR2I(mm(dx), mm(dy)))
        fp.Value().SetVisible(False)
    draw_labels(board, positions)
    filler = pcbnew.ZONE_FILLER(board)
    filler.Fill(board.Zones())
    stitch(board)
    filler.Fill(board.Zones())
    pcbnew.SaveBoard(str(PCB), board)
    gen_pcb.write_project(0.0)
    print("saved", PCB)


if __name__ == "__main__":
    main()
