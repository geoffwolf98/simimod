#!/usr/bin/env python3
"""
simimod (Licence: 0BSD, see COPYING) - makes the built-in fallback SoundFont (src/basicfont.h): a small
General MIDI set from simple waveforms made here (no samples from anyone
else), used when there is no .sf2 in the card's SIMIMOD folder.

  python3 tools/mksf2.py src/basicfont.h [basic.sf2]

All 128 GM programs map onto a few synthetic instruments by family, each
with its own envelope; bank 128 preset 0 is a drum kit made from noise and
pitch-swept sine bursts.
"""
import math, random, struct, sys

random.seed(1)
CYCLE = 128            # samples in one loop cycle
ROOT = 60              # the key the cycle is pitched for
ROOT_HZ = 440.0 * 2 ** ((ROOT - 69) / 12)
CYC_RATE = int(round(CYCLE * ROOT_HZ))   # sample rate so the cycle plays at ROOT

def clip(v):
    return max(-32767, min(32767, int(round(v))))

def cycle(fn, harmonics_limit=None):
    return [clip(fn(i / CYCLE) * 30000) for i in range(CYCLE)]

def additive(amps):
    def f(t):
        return sum(a * math.sin(2 * math.pi * (k + 1) * t) for k, a in enumerate(amps))
    peak = max(abs(f(i / 512)) for i in range(512))
    return lambda t: f(t) / peak

def band_saw(n=24):
    return additive([((-1) ** k) / (k + 1) for k in range(n)])

def band_square(n=24):
    return additive([(1.0 / (k + 1)) if k % 2 == 0 else 0 for k in range(n)])

def band_tri(n=12):
    return additive([((-1) ** (k // 2)) / ((k + 1) ** 2) if k % 2 == 0 else 0 for k in range(n)])

def pulse25(n=24):
    return additive([math.sin(math.pi * (k + 1) * 0.25) / (k + 1) for k in range(n)])

# (name, cycle generator)
WAVES = [
    ("Sine", additive([1.0])),
    ("Soft", additive([1.0, 0.5, 0.25, 0.12, 0.06])),        # piano-ish / mallet
    ("Organ", additive([1.0, 0.7, 0.0, 0.5, 0.0, 0.3, 0.0, 0.2])),
    ("Saw", band_saw()),
    ("Square", band_square()),
    ("Tri", band_tri()),
    ("Pulse", pulse25()),
    ("Reed", additive([0.6, 1.0, 0.8, 0.5, 0.35, 0.2, 0.12, 0.06])),
]

samples = []   # (name, data, rate, loop_start, loop_end, root)
for name, fn in WAVES:
    d = cycle(fn)
    samples.append((name, d * 4, CYC_RATE, 0, CYCLE * 4, ROOT))

# drum samples (one-shot)
DR = 22050
def noise_burst(n, decay, lp=0.0):
    out, prev = [], 0.0
    for i in range(n):
        v = random.uniform(-1, 1)
        prev = prev * lp + v * (1 - lp)
        out.append(clip(prev * 30000 * math.exp(-i / (decay * DR))))
    return out

def sine_sweep(n, f0, f1, decay):
    out, ph = [], 0.0
    for i in range(n):
        f = f1 + (f0 - f1) * math.exp(-i / (0.02 * DR))
        ph += 2 * math.pi * f / DR
        out.append(clip(math.sin(ph) * 30000 * math.exp(-i / (decay * DR))))
    return out

kick = sine_sweep(int(0.35 * DR), 160, 45, 0.12)
snare = [clip(a * 0.6 + b * 0.5) for a, b in zip(noise_burst(int(0.25 * DR), 0.06), sine_sweep(int(0.25 * DR), 260, 180, 0.05))]
hat = noise_burst(int(0.12 * DR), 0.025)
cymbal = noise_burst(int(1.0 * DR), 0.35)
tom = sine_sweep(int(0.4 * DR), 220, 110, 0.15)
clap = noise_burst(int(0.2 * DR), 0.05, 0.3)
DRUM_BASE = len(samples)
for nm, d in [("Kick", kick), ("Snare", snare), ("Hat", hat), ("Cymbal", cymbal), ("Tom", tom), ("Clap", clap)]:
    samples.append((nm, d, DR, 0, 0, 60))

# instruments: (name, sample index, attack, decay, sustain_cB, release, looped)
# times in seconds; sustain as attenuation in centibels (0 = full)
INSTS = [
    ("Piano", 1, 0.002, 1.8, 600, 0.4, 1),
    ("E.Piano", 0, 0.002, 1.5, 450, 0.4, 1),
    ("Mallet", 1, 0.001, 0.6, 960, 0.3, 1),
    ("Organ", 2, 0.01, 0.0, 0, 0.08, 1),
    ("Guitar", 6, 0.002, 1.2, 700, 0.3, 1),
    ("Bass", 5, 0.003, 0.8, 300, 0.15, 1),
    ("Strings", 3, 0.25, 0.0, 0, 0.6, 1),
    ("Brass", 3, 0.06, 0.3, 150, 0.25, 1),
    ("Reed", 7, 0.04, 0.0, 0, 0.2, 1),
    ("Flute", 5, 0.06, 0.0, 0, 0.25, 1),
    ("Lead", 4, 0.005, 0.0, 0, 0.15, 1),
    ("Pad", 3, 0.6, 0.0, 0, 1.2, 1),
    ("Square", 4, 0.002, 0.0, 0, 0.1, 1),
]
# GM family (program // 8) to instrument
FAMILY = [0, 2, 3, 4, 5, 6, 6, 7, 8, 9, 10, 11, 11, 4, 2, 2]
#        piano chrom organ guitar bass strings ens brass reed pipe lead pad fx ethnic perc sfx

DRUMS = [  # key range -> drum sample, root key, attenuation
    (35, 36, 0, 60, 0), (37, 37, 5, 62, 30), (38, 40, 1, 60, 0), (41, 41, 4, 48, 0), (42, 42, 2, 64, 30),
    (43, 43, 4, 52, 0), (44, 44, 2, 62, 40), (45, 45, 4, 55, 0), (46, 46, 2, 58, 20), (47, 48, 4, 59, 0),
    (49, 49, 3, 60, 40), (50, 50, 4, 64, 0), (51, 51, 3, 66, 60), (52, 53, 3, 62, 50), (54, 54, 2, 70, 40),
    (55, 55, 3, 64, 50), (56, 56, 5, 72, 60), (57, 57, 3, 60, 40), (58, 81, 2, 66, 60),
]

def tc(sec):   # seconds to timecents
    return -12000 if sec <= 0.001 else int(round(1200 * math.log2(sec)))

def gen(op, val):
    return struct.pack("<Hh", op, val)

def gen_range(op, lo, hi):
    return struct.pack("<HBB", op, lo, hi)

# ---- build the chunks ----
smpl = b""
shdr = b""
pos = 0
for name, d, rate, ls, le, root in samples:
    data = struct.pack("<%dh" % len(d), *d) + b"\0\0" * 46   # 46 zero samples after each
    start = pos
    end = pos + len(d)
    shdr += struct.pack("<20sIIIIIBbHH", name.encode()[:20], start, end, start + ls, start + le, rate, root, 0, 0, 1)
    smpl += data
    pos += len(d) + 46
shdr += struct.pack("<20sIIIIIBbHH", b"EOS", 0, 0, 0, 0, 0, 0, 0, 0, 0)

inst = b""
ibag = b""
igen = b""
ngen = 0
nbag = 0
def add_zone(gens):
    global ibag, igen, ngen, nbag
    ibag += struct.pack("<HH", ngen, 0)
    for g in gens:
        igen += g
        ngen += 1
    nbag += 1

inst_index = {}
for i, (nm, si, att, dec, sus, rel, loop) in enumerate(INSTS):
    inst += struct.pack("<20sH", nm.encode(), nbag)
    gens = [gen(34, tc(att)), gen(36, tc(dec) if dec > 0 else -12000), gen(37, sus), gen(38, tc(rel)),
            gen(54, 1 if loop else 0), gen(53, si)]
    if dec == 0:
        gens = [gen(34, tc(att)), gen(37, sus), gen(38, tc(rel)), gen(54, 1 if loop else 0), gen(53, si)]
    add_zone(gens)
    inst_index[nm] = i
drum_inst = len(INSTS)
inst += struct.pack("<20sH", b"Drums", nbag)
for lo, hi, ds, root, att in DRUMS:
    add_zone([gen_range(43, lo, hi), gen(48, att), gen(38, tc(0.3)), gen(58, root), gen(54, 0), gen(53, DRUM_BASE + ds)])
inst += struct.pack("<20sH", b"EOI", nbag)
ibag += struct.pack("<HH", ngen, 0)
igen += struct.pack("<HH", 0, 0)

GM = ["Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-tonk Piano", "Electric Piano 1",
      "Electric Piano 2", "Harpsichord", "Clavinet"]
phdr = b""
pbag = b""
pgen = b""
npg = 0
npb = 0
def add_preset(name, prog, bank, inst_no):
    global phdr, pbag, pgen, npg, npb
    phdr += struct.pack("<20sHHHIII", name.encode()[:20], prog, bank, npb, 0, 0, 0)
    pbag += struct.pack("<HH", npg, 0)
    pgen += gen(41, inst_no)
    npg += 1
    npb += 1

for p in range(128):
    fam = p // 8
    ins = FAMILY[fam]
    if p in (4, 5):
        ins = 1                     # electric pianos
    if p in (8, 9, 10, 11, 12, 13, 14):
        ins = 2                     # mallets
    if p in (80, 81):
        ins = 12                    # square / saw leads
    add_preset("GM %d" % (p + 1), p, 0, ins)
add_preset("Drums", 0, 128, drum_inst)
phdr += struct.pack("<20sHHHIII", b"EOP", 0, 0, npb, 0, 0, 0)
pbag += struct.pack("<HH", npg, 0)
pgen += struct.pack("<HH", 0, 0)

def chunk(cid, data):
    if len(data) & 1:
        data += b"\0"
    return cid + struct.pack("<I", len(data)) + data

def lst(lid, body):
    return chunk(b"LIST", lid + body)

info = lst(b"INFO", chunk(b"ifil", struct.pack("<HH", 2, 1)) + chunk(b"isng", b"EMU8000\0") +
           chunk(b"INAM", b"simimod basic\0") + chunk(b"ICMT", b"Made by simimod tools/mksf2.py from simple waveforms\0"))
sdta = lst(b"sdta", chunk(b"smpl", smpl))
pdta = lst(b"pdta", chunk(b"phdr", phdr) + chunk(b"pbag", pbag) + chunk(b"pmod", b"\0" * 10) + chunk(b"pgen", pgen) +
           chunk(b"inst", inst) + chunk(b"ibag", ibag) + chunk(b"imod", b"\0" * 10) + chunk(b"igen", igen) +
           chunk(b"shdr", shdr))
body = b"sfbk" + info + sdta + pdta
sf2 = b"RIFF" + struct.pack("<I", len(body)) + body

if len(sys.argv) > 2:
    open(sys.argv[2], "wb").write(sf2)
with open(sys.argv[1], "w") as f:
    f.write("/* generated by tools/mksf2.py - simimod's built-in fallback SoundFont (%d bytes) */\n" % len(sf2))
    f.write("#include <stdint.h>\n__attribute__((aligned(4))) const uint8_t basicfont[%d] = {" % len(sf2))
    for i, b in enumerate(sf2):
        f.write(("\n" if i % 24 == 0 else "") + "%d," % b)
    f.write("\n};\nconst uint32_t basicfont_len = %d;\n" % len(sf2))
print("SoundFont %d bytes, %d samples" % (len(sf2), len(samples)))
