# Contributing

Reviews, measurements, fixes and new ideas are all welcome. For a larger change, open an issue first.

## Where help is needed

- **Layout and schematic review:** [the open questions](docs/changes.md#what-a-reviewer-could-look-at)
- **A first build** that follows the [bring-up plan](docs/bring-up.md), with measured results
- **Firmware** that follows the [rules](docs/firmware.md#rules). The [safety core](docs/firmware.md#safety-core) exists. Missing are a receiver for each side that works on its own, the forwarder, and a first run on a board
- **Simulation** of the converter, the surge protection or the bus

Ideas for the next revision:

- A 5 V cut-off that also stops a shorted converter switch
- Let the Pico measure the 2.5 V reference and read back `BGE`
- ESD protection on the CAN lines
- Relay feedback

## Making a change

You need KiCad 9 with its Python module and libraries. Routing also needs Docker and [Freerouting](https://github.com/freerouting/freerouting) 2.6.0 in `tools/freerouting/`.

1. Edit `scripts/circuit.py`. It is the only source of parts and connections. New parts also need a place in `gen_sch.py` and `gen_pcb.py`.
2. Draw the schematic again: `python3 scripts/gen_sch.py`. Then accept the change: `python3 scripts/check.py --accept "what and why"` lists every difference from `circuit.lock.json` and stores the new circuit. Read the list: it should hold your change and nothing else.
3. If the board changes: `sh scripts/route_until_ok.sh`. This **replaces** `hardware/v1.2.kicad_pcb` with a newly routed board, so edits made by hand in KiCad are lost.
4. Run the checks: `python3 scripts/check.py`. It must report 0 failures.
5. Update the order files: `python3 scripts/gen_fab.py`, then `python3 scripts/check.py --fab`
6. Update the schematic PDF and the pictures: `python3 scripts/export_images.py --3d`. This needs `pdftoppm` (package `poppler-utils`), Pillow and the [KiCad 3D models](https://gitlab.com/kicad/libraries/kicad-packages3D). Leave out `--3d` to skip the large render.

Small edits can also be made directly in KiCad's PCB editor. Copy them to `gen_pcb.py` as well, or they disappear the next time the board is generated.

If you change `firmware/`, run `make -C firmware test`. A changed rule or time limit needs a test just inside and just outside of it, and the same change in [docs/firmware.md](docs/firmware.md).

## Pull requests

- One subject per pull request, with the reason for the change.
- Say what you calculated, simulated or measured, and what you did not.
- Give the datasheet and section for new values.
- If a change affects the bypass, the gating or the supplies, update [docs/safety.md](docs/safety.md), and add a check to `check.py` where possible.

Contributions are published under the licenses named in the [README](README.md#license).
