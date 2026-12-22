#!/bin/sh
# End-to-end host verification suite for scripts/shims/eng2rb.c
# Tests: strict -Werror compile, WAV/AIFF/MP3/FLAC/M4A analysis,
#        Denon Engine m.db SQLite3 + zlib PerformanceData import,
#        independent Python DeviceSQL export.pdb & ANLZ0000.{DAT,EXT,2EX} verification,
#        LAME delay compensation, 3-band separation, and gig-safety invariants.
set -eu

REPO_ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
TMP="$(mktemp -d "${TMPDIR:-/tmp}/eng2rb-test.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

BIN="$TMP/eng2rb"
USB="$TMP/usb"
mkdir -p "$USB/Music" "$USB/Engine Library/Database2"

echo "[1/6] Compiling eng2rb with -O2 -std=gnu11 -Wall -Wextra -Werror..."
gcc -O2 -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
    -o "$BIN" "$REPO_ROOT/scripts/shims/eng2rb.c" -lm

echo "[2/6] Generating synthetic WAV, AIFF, MP3 (ID3v2+Xing+LAME), FLAC, M4A & Denon m.db..."
python3 - "$USB" <<'PY'
import math, os, sqlite3, struct, sys, zlib

usb = sys.argv[1]
music = os.path.join(usb, "Music")
sr = 44100
dur_s = 6.0
bpm = 126.0
beat_s = 60.0 / bpm
n_samples = int(sr * dur_s)

def synth_samples():
    out = []
    for i in range(n_samples):
        t = i / sr
        bt = t % beat_s
        # Kick drum (55 Hz decaying burst) on every beat
        kick = 0.0
        if bt < 0.18:
            kick = 0.85 * math.exp(-bt * 24.0) * math.sin(2.0 * math.pi * 55.0 * bt)
        # Hi-hat (high-frequency burst) on the off-beat (0.5 beat)
        ot = (t + beat_s * 0.5) % beat_s
        hat = 0.0
        if ot < 0.08:
            # Deterministic crisp HF energy ~7-10 kHz
            hat = 0.55 * math.exp(-ot * 45.0) * (
                math.sin(2.0 * math.pi * 7200.0 * ot) * 0.6 +
                math.sin(2.0 * math.pi * 9800.0 * ot) * 0.4
            )
        val = max(-0.98, min(0.98, kick + hat))
        out.append(int(val * 32767.0))
    return out

pcm = synth_samples()

# --- 1. WAV (16-bit stereo PCM, 44.1 kHz, 126 BPM) ---
wav_path = os.path.join(music, "DJ Test - Bass Kick.wav")
data_bytes = b"".join(struct.pack("<hh", s, s) for s in pcm)
fmt_chunk = struct.pack("<HHIIHH", 1, 2, sr, sr * 4, 4, 16)
riff_sz = 4 + (8 + len(fmt_chunk)) + (8 + len(data_bytes))
with open(wav_path, "wb") as f:
    f.write(b"RIFF" + struct.pack("<I", riff_sz) + b"WAVE")
    f.write(b"fmt " + struct.pack("<I", len(fmt_chunk)) + fmt_chunk)
    f.write(b"data" + struct.pack("<I", len(data_bytes)) + data_bytes)

# --- 2. AIFF (16-bit BE stereo PCM, 44.1 kHz, NAME/AUTH chunks) ---
def pad_even(b):
    return b + (b"\x00" if len(b) % 2 else b"")

def be_ieee80(rate):
    # Proper 80-bit IEEE extended float for positive integer sample rates
    val = int(rate)
    shift = val.bit_length() - 1
    exp = 16383 + shift
    mant = val << (63 - shift)
    return struct.pack(">HQ", exp, mant)

aiff_path = os.path.join(music, "Polish_Track.aiff")
comm = struct.pack(">hIh", 2, n_samples, 16) + be_ieee80(sr)
ssnd = struct.pack(">II", 0, 0) + b"".join(struct.pack(">hh", s, s) for s in pcm)
name_b = pad_even("Zażółć gęślą jaźń".encode("utf-8"))
auth_b = pad_even("Łukasz DJ".encode("utf-8"))
body = (
    b"AIFF"
    + b"COMM" + struct.pack(">I", len(comm)) + comm
    + b"NAME" + struct.pack(">I", len(name_b)) + name_b
    + b"AUTH" + struct.pack(">I", len(auth_b)) + auth_b
    + b"SSND" + struct.pack(">I", len(ssnd)) + ssnd
)
with open(aiff_path, "wb") as f:
    f.write(b"FORM" + struct.pack(">I", len(body)) + body)

# --- 3. MP3 (ID3v2.3 + Xing/Info + LAME delay 576 + MPEG-1 L3 frames @ 128 kbps 44.1 kHz) ---
def syncsafe(x):
    return bytes([(x >> 21) & 0x7F, (x >> 14) & 0x7F, (x >> 7) & 0x7F, x & 0x7F])

def id3_text(fid, txt):
    payload = b"\x03" + txt.encode("utf-8") + b"\x00"  # UTF-8 encoding
    return fid.encode("ascii") + struct.pack(">IH", len(payload), 0) + payload

id3_body = (
    id3_text("TIT2", "Głośny Test MP3")
    + id3_text("TPE1", "Artysta PL")
    + id3_text("TBPM", "128")
    + id3_text("TKEY", "8A")
    + id3_text("TCON", "House")
)
id3_hdr = b"ID3\x03\x00\x00" + syncsafe(len(id3_body)) + id3_body

def make_mp3_frame(gain_l, gain_r, side_extra=b""):
    # MPEG-1, Layer 3, no CRC, 128 kbps (idx 9), 44100 Hz (idx 0), no pad, stereo (mode 0)
    hdr = bytes([0xFF, 0xFB, 0x90, 0x00])
    # 417 bytes total -> 413 bytes after header, 32 bytes side info (MPEG1 stereo)
    side = bytearray(32)
    # Place non-zero global_gain / part2_3_length in granule 0 ch 0 & ch 1
    # Bit offsets for MPEG-1 stereo side_info:
    # main_data_begin(9) private_bits(3) scfsi(8) = 20 bits
    # granule 0 ch 0 (59 bits): part2_3_len(12) big_values(9) global_gain(8) ...
    def put_bits(buf, bitpos, nbits, val):
        for i in range(nbits):
            b = (val >> (nbits - 1 - i)) & 1
            pos = bitpos + i
            if b:
                buf[pos >> 3] |= (0x80 >> (pos & 7))
    # gr0 ch0
    put_bits(side, 20, 12, 800)
    put_bits(side, 32, 9, 180)
    put_bits(side, 41, 8, gain_l)
    # gr0 ch1
    put_bits(side, 79, 12, 800)
    put_bits(side, 91, 9, 180)
    put_bits(side, 100, 8, gain_r)
    # gr1 ch0
    put_bits(side, 138, 12, 800)
    put_bits(side, 150, 9, 180)
    put_bits(side, 159, 8, gain_l)
    # gr1 ch1
    put_bits(side, 197, 12, 800)
    put_bits(side, 209, 9, 180)
    put_bits(side, 218, 8, gain_r)
    payload = bytes(side) + side_extra
    payload = payload.ljust(413, b"\x00")[:413]
    return hdr + payload

# Xing/LAME info frame (MPEG1 stereo side info = 32 bytes -> Xing starts at offset 4 + 32 = 36)
n_audio_frames = 200  # ~5.22s
xing_payload = bytearray(413)
xing_payload[32:36] = b"Info"
xing_payload[36:40] = struct.pack(">I", 0x0F)  # frames + bytes + toc + quality
xing_payload[40:44] = struct.pack(">I", n_audio_frames)
xing_payload[44:48] = struct.pack(">I", n_audio_frames * 417)
for k in range(100):
    xing_payload[48 + k] = int(k * 255 / 99)
xing_payload[148:152] = struct.pack(">I", 100)  # VBR quality
# LAME tag at 36 + 120 = 156 (in payload: 32 + 120 = 152)
lame_off = 32 + 120
xing_payload[lame_off:lame_off + 9] = b"LAME3.100"
# Encoder delay=576, padding=1152 packed into 3 bytes at lame_off + 21
delay, pad = 576, 1152
xing_payload[lame_off + 21] = (delay >> 4) & 0xFF
xing_payload[lame_off + 22] = ((delay & 0x0F) << 4) | ((pad >> 8) & 0x0F)
xing_payload[lame_off + 23] = pad & 0xFF
xing_frame = bytes([0xFF, 0xFB, 0x90, 0x00]) + bytes(xing_payload)

mp3_frames = [id3_hdr, xing_frame]
for fi in range(n_audio_frames):
    # Pulse global_gain strongly every 18 frames (~128 BPM)
    g = 210 if (fi % 18) < 3 else 120
    mp3_frames.append(make_mp3_frame(g, g))

mp3_path = os.path.join(music, "Synth - MP3 LAME.mp3")
with open(mp3_path, "wb") as f:
    f.write(b"".join(mp3_frames))

# --- 4. FLAC (STREAMINFO + VORBIS_COMMENT + VERBATIM frames) ---
def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if (c & 0x80) else (c << 1) & 0xFF
    return c

def crc16(data):
    c = 0
    for b in data:
        c ^= (b << 8)
        for _ in range(8):
            c = ((c << 1) ^ 0x8005) & 0xFFFF if (c & 0x8000) else (c << 1) & 0xFFFF
    return c

flac_bs = 1024
n_flac_blocks = 258  # ~5.99 seconds
total_flac_samples = flac_bs * n_flac_blocks
# STREAMINFO (34 bytes)
si = struct.pack(">HH", flac_bs, flac_bs) + b"\x00\x00\x00\x00\x00\x00"
# sr(20) ch-1(3) bps-1(5) total_samples(36) = 64 bits
packed_sr = (sr << 44) | (1 << 41) | (15 << 36) | total_flac_samples
si += struct.pack(">Q", packed_sr) + b"\x00" * 16

# VORBIS_COMMENT
def vc_str(s):
    b = s.encode("utf-8")
    return struct.pack("<I", len(b)) + b

vc_entries = ["TITLE=FLAC Lossless Test", "ARTIST=Pure C Decoder", "BPM=124", "KEY=5A"]
vc = vc_str("eng2rb-test") + struct.pack("<I", len(vc_entries)) + b"".join(vc_str(e) for e in vc_entries)

def make_flac_verbatim_frame(frame_no, block_samples_l, block_samples_r):
    # fixed blocking, sync 0xFFF8, blocksize 1024 (code 0x0A), sr 44.1 (code 0x09),
    # channel assignment stereo (0x01), sample size 16-bit (0x04), reserved 0
    hdr = bytearray([0xFF, 0xF8, 0xA9, 0x18])
    # UTF-8 coded frame number (supports < 128)
    hdr.append(frame_no & 0x7F)
    hdr.append(crc8(hdr))
    body = bytearray()
    for ch in (block_samples_l, block_samples_r):
        body.append(0x02)  # subframe type VERBATIM (0b000001 << 1), wasted=0
        for s in ch:
            body += struct.pack(">h", s)
    frame = bytes(hdr) + bytes(body)
    return frame + struct.pack(">H", crc16(frame))

flac_path = os.path.join(music, "Lossless.flac")
with open(flac_path, "wb") as f:
    f.write(b"fLaC")
    f.write(bytes([0x00]) + struct.pack(">I", len(si))[1:] + si)
    f.write(bytes([0x84]) + struct.pack(">I", len(vc))[1:] + vc)
    for fi in range(n_flac_blocks):
        off = fi * flac_bs
        seg = pcm[off:off + flac_bs]
        if len(seg) < flac_bs:
            seg = seg + [0] * (flac_bs - len(seg))
        f.write(make_flac_verbatim_frame(fi, seg, seg))

# --- 5. M4A / MP4 (ftyp + moov/trak/mdia/mdhd + stsz + udta/meta/ilst) ---
def box(btype, payload):
    return struct.pack(">I", 8 + len(payload)) + btype + payload

def itunes_text(tag, txt):
    return box(tag, box(b"data", struct.pack(">II", 1, 0) + txt.encode("utf-8")))

mdhd = box(b"mdhd", struct.pack(">IIII", 0, 0, 0, sr) + struct.pack(">I", int(sr * 5.0)) + b"\x00\x00\x00\x00")
stsz_sizes = [600 if (i % 20) < 3 else 180 for i in range(215)]
stsz = box(b"stsz", struct.pack(">III", 0, 0, len(stsz_sizes)) + b"".join(struct.pack(">I", s) for s in stsz_sizes))
ilst = box(b"ilst",
           itunes_text(b"\xa9nam", "AAC Test Track") +
           itunes_text(b"\xa9ART", "MP4 Box Artist") +
           itunes_text(b"\xa9gen", "Techno") +
           box(b"tmpo", box(b"data", struct.pack(">IIH", 21, 0, 130))))
meta = box(b"meta", struct.pack(">I", 0) + ilst)
moov = box(b"moov", box(b"trak", box(b"mdia", mdhd + box(b"minf", box(b"stbl", stsz)))) + box(b"udta", meta))
m4a_path = os.path.join(music, "Boxed.m4a")
with open(m4a_path, "wb") as f:
    f.write(box(b"ftyp", b"M4A \x00\x00\x00\x00M4A mp42") + moov)

# --- 6. Denon Engine Library/Database2/m.db ---
def eng_blob(raw):
    return struct.pack(">I", len(raw)) + zlib.compress(raw)

# QuickCues: 2 hot cues at 1.0s and 2.5s
qc_raw = struct.pack(">Q", 8)
for idx, (name, sec, r, g, b) in enumerate([
    ("Intro", 1.0, 255, 40, 40),
    ("Drop",  2.5, 40, 255, 40),
    ("", -1.0, 0, 0, 0), ("", -1.0, 0, 0, 0),
    ("", -1.0, 0, 0, 0), ("", -1.0, 0, 0, 0),
    ("", -1.0, 0, 0, 0), ("", -1.0, 0, 0, 0),
]):
    nb = name.encode("utf-8")
    qc_raw += struct.pack(">I", len(nb)) + nb + struct.pack(">d", sec * sr if sec >= 0 else -1.0)
    qc_raw += bytes([255, r, g, b])

# Loops: 1 saved loop from 2.0s to 4.0s
lp_raw = struct.pack(">Q", 1)
lname = b"Main Loop"
lp_raw += struct.pack(">I", len(lname)) + lname
lp_raw += struct.pack(">dd", 2.0 * sr, 4.0 * sr)
lp_raw += bytes([1, 1, 255, 0, 180, 255])

# BeatData: 126 BPM, first beat at 0.05s
bd_raw = struct.pack(">dQd", float(sr), 1, 0.05 * sr)

mdb_path = os.path.join(usb, "Engine Library", "Database2", "m.db")
con = sqlite3.connect(mdb_path)
con.execute("""
CREATE TABLE Track (
  id INTEGER PRIMARY KEY,
  title TEXT, artist TEXT, album TEXT, genre TEXT, key TEXT,
  bpm INTEGER, bpmAnalyzed REAL, length INTEGER, bitrate INTEGER, year INTEGER,
  path TEXT, filename TEXT
)""")
con.execute("""
CREATE TABLE Playlist (
  id INTEGER PRIMARY KEY, title TEXT, parentListId INTEGER,
  nextListId INTEGER, isPersisted INTEGER
)""")
con.execute("""
CREATE TABLE PlaylistEntity (
  id INTEGER PRIMARY KEY, listId INTEGER, trackId INTEGER, nextEntityId INTEGER
)""")
con.execute("""
CREATE TABLE PerformanceData (
  trackId INTEGER PRIMARY KEY,
  quickCues BLOB, loops BLOB, beatData BLOB
)""")
con.execute("INSERT INTO Track VALUES (10, 'Engine Kick PL', 'Denon DJ', 'Club EP', 'House', '8A', 126, 126.0, 6, 1411, 2025, '../../Music/DJ Test - Bass Kick.wav', 'DJ Test - Bass Kick.wav')")
con.execute("INSERT INTO Track VALUES (11, 'Zażółć AIFF', 'Łukasz', 'Album', 'Techno', '6A', 126, 126.0, 6, 1411, 2025, 'Music/Polish_Track.aiff', 'Polish_Track.aiff')")
# Folder (id=1) -> nested child playlist (id=2); plus non-persisted ghost (id=3)
con.execute("INSERT INTO Playlist VALUES (1, 'Kluby 2025', 0, 0, 1)")
con.execute("INSERT INTO Playlist VALUES (2, 'Peak Hour Set', 1, 0, 1)")
con.execute("INSERT INTO Playlist VALUES (3, 'Ghost Deleted', 0, 0, 0)")
# Intentionally reversed rowid vs nextEntityId: entity 2 (track 10) -> entity 1 (track 11) -> 0
con.execute("INSERT INTO PlaylistEntity VALUES (1, 2, 11, 0)")
con.execute("INSERT INTO PlaylistEntity VALUES (2, 2, 10, 1)")
con.execute("INSERT INTO PerformanceData VALUES (10, ?, ?, ?)", (eng_blob(qc_raw), eng_blob(lp_raw), eng_blob(bd_raw)))
con.commit()
con.close()
print("  generated 5 audio files + m.db")
PY

MDB_SHA_BEFORE="$(sha256sum "$USB/Engine Library/Database2/m.db" | awk '{print $1}')"

echo "[3/6] Running eng2rb on test USB..."
"$BIN" "$USB"
PDB="$USB/PIONEER/rekordbox/export.pdb"
test -f "$PDB"
test -f "$USB/PIONEER/rekordbox/.dualbootdenonengine_generated"

MDB_SHA_AFTER="$(sha256sum "$USB/Engine Library/Database2/m.db" | awk '{print $1}')"
if [ "$MDB_SHA_BEFORE" != "$MDB_SHA_AFTER" ]; then
    echo "FAIL: Engine m.db was modified!" >&2
    exit 1
fi

echo "[4/6] Verifying export.pdb (--verify) & ANLZ0000.{DAT,EXT,2EX} (--dump-anlz)..."
"$BIN" --verify "$PDB"
for f in "$USB"/PIONEER/USBANLZ/P*/*/ANLZ0000.*; do
    "$BIN" --dump-anlz "$f" >/dev/null
done

echo "[5/6] Independent Python structural audit of DeviceSQL export.pdb & ANLZ files..."
python3 - "$USB" <<'PY'
import os, struct, sys

usb = sys.argv[1]
pdb_path = os.path.join(usb, "PIONEER", "rekordbox", "export.pdb")
data = open(pdb_path, "rb").read()
assert len(data) >= 4096 and len(data) % 4096 == 0, f"bad pdb size {len(data)}"
unk0, len_page, num_tables, next_unused, unk1, seq, gap = struct.unpack_from("<IIIIIII", data, 0)
assert len_page == 4096 and num_tables == 20, f"bad hdr page={len_page} tables={num_tables}"

def read_dsql_str(row, off):
    lead = row[off]
    if lead == 0x90:
        ln = struct.unpack_from("<H", row, off + 1)[0]
        raw = row[off + 4:off + ln]
        return raw.decode("utf-16-le", errors="strict")
    assert lead & 1, f"unexpected string lead 0x{lead:02x} at {off}"
    ln = lead >> 1
    assert ln >= 1
    return row[off + 1:off + ln].decode("ascii", errors="strict")

def iter_table_rows(tidx):
    ttype, empty_cand, first_page, last_page = struct.unpack_from("<IIII", data, 28 + tidx * 16)
    assert ttype == tidx
    p = first_page
    seen = set()
    while p != 0 and p != empty_cand:
        assert p not in seen and p * 4096 + 4096 <= len(data)
        seen.add(p)
        pg = data[p * 4096:(p + 1) * 4096]
        _gap, page_idx, ptype, next_page = struct.unpack_from("<IIII", pg, 0)
        pflags = pg[27]
        if (pflags & 0x40) == 0:
            ng = ((pg[24] | ((pg[25] & 0x1F) << 8)) - 1) // 16 + 1
            num_rows = pg[24] | ((pg[25] & 0x1F) << 8)
            for ri in range(num_rows):
                gidx = ri // 16
                gbase = 4096 - 36 * (gidx + 1)
                slot = ri % 16
                flags = struct.unpack_from("<H", pg, gbase + 2)[0]
                if not (flags & (1 << slot)):
                    continue
                roff = struct.unpack_from("<H", pg, gbase + 34 - slot * 2)[0]
                yield pg[40 + roff:]
        if p == last_page or next_page == 0:
            break
        p = next_page

tracks = {}
for row in iter_table_rows(0):
    tid = struct.unpack_from("<I", row, 0x48)[0]
    tempo = struct.unpack_from("<I", row, 0x38)[0]
    offs = struct.unpack_from("<21H", row, 0x5E)
    title = read_dsql_str(row, offs[17])
    file_path = read_dsql_str(row, offs[20])
    anlz_path = read_dsql_str(row, offs[14])
    tracks[file_path] = (tid, title, tempo / 100.0, anlz_path)

print(f"  parsed {len(tracks)} tracks from export.pdb:")
for fp, (tid, title, bpm, ap) in sorted(tracks.items()):
    print(f"    [{tid}] {fp} | title={title!r} | bpm={bpm:.2f} | anlz={ap}")
assert len(tracks) == 5, f"expected 5 tracks, got {len(tracks)}"
assert tracks["/Music/DJ Test - Bass Kick.wav"][1] == "Engine Kick PL"
assert "Zażółć" in tracks["/Music/Polish_Track.aiff"][1], "UTF-16LE Polish title mismatch!"
assert "Głośny" in tracks["/Music/Synth - MP3 LAME.mp3"][1], "ID3v2 UTF-8 Polish title mismatch!"
assert tracks["/Music/Lossless.flac"][1] == "FLAC Lossless Test"
assert tracks["/Music/Boxed.m4a"][1] == "AAC Test Track"

playlists = {}
for row in iter_table_rows(7):
    parent_id, _unk, sort_order, pid, raw_is_folder = struct.unpack_from("<IIIII", row, 0)
    name = read_dsql_str(row, 20)
    playlists[name] = (pid, parent_id, sort_order, raw_is_folder)
print(f"  playlists: {playlists}")
assert "Kluby 2025" in playlists and playlists["Kluby 2025"][3] == 4, f"expected folder raw_is_folder=4: {playlists}"
assert "Peak Hour Set" in playlists and playlists["Peak Hour Set"][3] == 0
assert playlists["Peak Hour Set"][1] == playlists["Kluby 2025"][0], "Peak Hour Set must be nested under Kluby 2025!"
assert "Ghost Deleted" not in playlists, "isPersisted=0 playlist must NOT be exported!"
assert "DualBootDenonEngine Analyzed" in playlists

# Verify exact Engine DJ nextEntityId track order inside Peak Hour Set
peak_id = playlists["Peak Hour Set"][0]
id_to_title = {tid: title for _fp, (tid, title, _bpm, _ap) in tracks.items()}
pl_entries = []
for row in iter_table_rows(8):
    eidx, tr_id, pl_id = struct.unpack_from("<III", row, 0)
    if pl_id == peak_id:
        pl_entries.append((eidx, id_to_title.get(tr_id, "?")))
pl_entries.sort()
print(f"  Peak Hour Set order: {pl_entries}")
assert pl_entries == [(1, "Engine Kick PL"), (2, "Zażółć AIFF")], f"wrong nextEntityId order: {pl_entries}"

# Verify ANLZ TLV integrity & waveform separation for WAV
def parse_anlz(path):
    b = open(path, "rb").read()
    fourcc = b[0:4].decode("ascii")
    hlen, tlen = struct.unpack_from(">II", b, 4)
    assert fourcc == "PMAI" and hlen >= 12 and tlen == len(b), f"bad PMAI in {path}: hlen={hlen} tlen={tlen} sz={len(b)}"
    tags = [(fourcc, b[0:hlen], hlen)]
    pos = hlen
    while pos < len(b):
        fc = b[pos:pos + 4].decode("ascii")
        sh, st = struct.unpack_from(">II", b, pos + 4)
        assert sh >= 12 and pos + st <= len(b), f"bad tag {fc} in {path}"
        tags.append((fc, b[pos:pos + st], sh))
        pos += st
    assert pos == len(b)
    return tags

for fp, (tid, title, bpm, ap) in sorted(tracks.items()):
    base = usb + ap
    dat = dict((t[0], t) for t in parse_anlz(base))
    ext = dict((t[0], t) for t in parse_anlz(base[:-3] + "EXT"))
    e2  = dict((t[0], t) for t in parse_anlz(base[:-3] + "2EX"))
    for req in ("PMAI", "PPTH", "PQTZ", "PWAV", "PWV2"):
        assert req in dat, f"missing {req} in {base}"
    if fp.endswith(".mp3"):
        assert "PVBR" in dat, f"missing PVBR in MP3 {base}"
    for req in ("PMAI", "PPTH", "PWV3", "PWV4", "PWV5", "PCO2"):
        assert req in ext, f"missing {req} in EXT"
    for req in ("PMAI", "PPTH", "PWV6", "PWV7"):
        assert req in e2, f"missing {req} in 2EX"

    # Check PQTZ beats
    pqtz = dat["PQTZ"][1]
    nbeats = struct.unpack_from(">I", pqtz, 20)[0]
    assert nbeats >= 4, f"too few beats ({nbeats}) in {fp}"
    first_beat_ms = struct.unpack_from(">I", pqtz, 24 + 4)[0]
    if fp.endswith(".mp3"):
        # Verify LAME encoder delay compensation pushed first beat >= 13ms
        assert first_beat_ms >= 13, f"expected LAME delay compensation on MP3, got {first_beat_ms}ms"

    # Check PWV7 3-band detail non-zero
    pwv7 = e2["PWV7"][1][e2["PWV7"][2]:]
    assert len(pwv7) > 300 and len(pwv7) % 3 == 0
    lows = [pwv7[i + 1] for i in range(0, len(pwv7), 3)]
    highs = [pwv7[i + 2] for i in range(0, len(pwv7), 3)]
    mids = [pwv7[i] for i in range(0, len(pwv7), 3)]
    assert max(lows) > 0 and (max(highs) > 0 or max(mids) > 0), f"blank PWV7 on {fp}"
    if fp.endswith(".wav"):
        # Verify bass kick vs hi-hat spectral separation (low peaks > 10, high peaks > 5)
        assert max(lows) >= 12 and max(highs) >= 8, f"weak 3-band separation on WAV: low={max(lows)} high={max(highs)}"
        # Verify Engine hot cues + loop imported into PCOB & PCO2
        pcob_hot = [t for t in parse_anlz(base) if t[0] == "PCOB" and struct.unpack_from(">I", t[1], 12)[0] == 1]
        pcob_mem = [t for t in parse_anlz(base) if t[0] == "PCOB" and struct.unpack_from(">I", t[1], 12)[0] == 0]
        assert len(pcob_hot) == 1 and struct.unpack_from(">H", pcob_hot[0][1], 16)[0] == 2, "expected 2 hot cues in PCOB!"
        assert len(pcob_mem) == 1 and struct.unpack_from(">H", pcob_mem[0][1], 16)[0] == 1, "expected 1 saved loop in PCOB!"
        pco2_hot = [t for t in parse_anlz(base[:-3] + "EXT") if t[0] == "PCO2" and struct.unpack_from(">I", t[1], 12)[0] == 1]
        assert len(pco2_hot) == 1 and struct.unpack_from(">H", pco2_hot[0][1], 16)[0] == 2, "expected 2 hot cues in PCO2!"
print("  ANLZ0000.{DAT,EXT,2EX} + PWV3..7 + PQTZ + PCOB/PCO2 checks PASSED")
PY

echo "[6/6] Testing gig-safety invariants..."
# 6a. Incremental cache: 2nd run returns exit 2 and does not rewrite export.pdb
PDB_SHA1="$(sha256sum "$PDB" | awk '{print $1}')"
RC=0; "$BIN" "$USB" --quiet || RC=$?
test "$RC" -eq 2 || { echo "FAIL: expected exit 2 on cached re-run, got $RC" >&2; exit 1; }
PDB_SHA2="$(sha256sum "$PDB" | awk '{print $1}')"
test "$PDB_SHA1" = "$PDB_SHA2" || { echo "FAIL: cached re-run modified export.pdb!" >&2; exit 1; }

# 6b. Playlist-only m.db update rebuilds export.pdb WITHOUT re-analyzing audio
python3 - "$USB/Engine Library/Database2/m.db" <<'PY'
import os, sqlite3, sys, time
p = sys.argv[1]
con = sqlite3.connect(p)
con.execute("INSERT INTO Playlist VALUES (4, 'Afterparty PL', 0, 0, 1)")
con.execute("INSERT INTO PlaylistEntity VALUES (3, 4, 10, 0)")
con.commit()
con.close()
st = os.stat(p)
os.utime(p, (st.st_atime + 2, st.st_mtime + 2))
PY
RC=0; "$BIN" "$USB" --quiet || RC=$?
test "$RC" -eq 0 || { echo "FAIL: expected exit 0 after m.db playlist edit, got $RC" >&2; exit 1; }
"$BIN" --verify "$PDB" >/dev/null
python3 - "$PDB" <<'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
ttype, empty_cand, first_page, last_page = struct.unpack_from("<IIII", data, 28 + 7 * 16)
found = False
p = first_page
while p != 0 and p != empty_cand:
    pg = data[p * 4096:(p + 1) * 4096]
    _g, _i, _t, nxt = struct.unpack_from("<IIII", pg, 0)
    if (pg[27] & 0x40) == 0:
        nr = pg[24] | ((pg[25] & 0x1F) << 8)
        for ri in range(nr):
            gbase = 4096 - 36 * ((ri // 16) + 1)
            slot = ri % 16
            if not (struct.unpack_from("<H", pg, gbase + 2)[0] & (1 << slot)):
                continue
            roff = struct.unpack_from("<H", pg, gbase + 34 - slot * 2)[0]
            row = pg[40 + roff:]
            lead = row[20]
            if lead & 1:
                nm = row[21:20 + (lead >> 1)].decode("ascii", "ignore")
                if nm == "Afterparty PL":
                    found = True
    if p == last_page or nxt == 0:
        break
    p = nxt
assert found, "Afterparty PL missing after m.db playlist-only refresh!"
print("  m.db playlist-only refresh PASSED")
PY

# 6c. Single-track CLI JSON output
OUT_ONE="$TMP/one"
mkdir -p "$OUT_ONE"
JOUT="$("$BIN" --analyze-file "$USB/Music/DJ Test - Bass Kick.wav" --out-dir "$OUT_ONE" --rb-path "/Music/DJ Test - Bass Kick.wav" --json)"
echo "$JOUT" | grep -q '"wf_entries":' || { echo "FAIL: bad --json output: $JOUT" >&2; exit 1; }

# 6c. In-place safety: genuine Rekordbox USB without --out-root is never modified
RBUSB="$TMP/rbusb"
mkdir -p "$RBUSB/PIONEER/rekordbox" "$RBUSB/Music"
cp "$USB/Music/DJ Test - Bass Kick.wav" "$RBUSB/Music/"
printf 'GENUINE-REKORDBOX-SENTINEL' > "$RBUSB/PIONEER/rekordbox/export.pdb"
SENT_SHA="$(sha256sum "$RBUSB/PIONEER/rekordbox/export.pdb" | awk '{print $1}')"
RC=0; "$BIN" "$RBUSB" --quiet || RC=$?
test "$RC" -eq 2 || { echo "FAIL: expected exit 2 on genuine Rekordbox USB (in-place), got $RC" >&2; exit 1; }
test "$(sha256sum "$RBUSB/PIONEER/rekordbox/export.pdb" | awk '{print $1}')" = "$SENT_SHA" || { echo "FAIL: modified genuine Rekordbox export.pdb!" >&2; exit 1; }
test ! -d "$RBUSB/PIONEER/USBANLZ" || { echo "FAIL: wrote USBANLZ on genuine Rekordbox USB!" >&2; exit 1; }

# 6d. Zero-write shadow mode (--out-root) on Engine DJ USB: ZERO files touched on physical USB
ENG_RO="$TMP/eng_ro"
ENG_SH="$TMP/eng_shadow"
mkdir -p "$ENG_RO/Music" "$ENG_RO/Engine Library/Database2"
cp "$USB/Music/DJ Test - Bass Kick.wav" "$ENG_RO/Music/"
cp "$USB/Music/Polish_Track.aiff" "$ENG_RO/Music/"
cp "$USB/Engine Library/Database2/m.db" "$ENG_RO/Engine Library/Database2/m.db"
ENG_BEFORE="$(cd "$ENG_RO" && find . -type f -print0 | sort -z | xargs -0 sha256sum)"
RC=0; "$BIN" "$ENG_RO" --out-root "$ENG_SH" --quiet || RC=$?
test "$RC" -eq 0 || { echo "FAIL: shadow mode on Engine USB should exit 0, got $RC" >&2; exit 1; }
ENG_AFTER="$(cd "$ENG_RO" && find . -type f -print0 | sort -z | xargs -0 sha256sum)"
test "$ENG_BEFORE" = "$ENG_AFTER" || { echo "FAIL: shadow mode modified physical Engine USB!" >&2; exit 1; }
test ! -e "$ENG_RO/PIONEER" || { echo "FAIL: shadow mode created PIONEER on physical USB!" >&2; exit 1; }
test -f "$ENG_SH/PIONEER/rekordbox/export.pdb" || { echo "FAIL: missing shadow export.pdb!" >&2; exit 1; }
"$BIN" --verify "$ENG_SH/PIONEER/rekordbox/export.pdb" >/dev/null
echo "  zero-write Engine shadow mode PASSED"

# 6e. Automatic ZERO-WRITE MERGE (genuine Rekordbox export.pdb + Engine DJ m.db, NO markers!)
DUAL="$TMP/dualusb"
DUAL_SH="$TMP/dual_shadow"
mkdir -p "$DUAL/PIONEER/rekordbox" "$DUAL/Music" "$DUAL/Engine Library/Database2"
cp "$USB/Music/DJ Test - Bass Kick.wav" "$DUAL/Music/"
cp "$USB/Music/Polish_Track.aiff" "$DUAL/Music/"
cp "$USB/Engine Library/Database2/m.db" "$DUAL/Engine Library/Database2/m.db"
# Build a real genuine Rekordbox export.pdb containing /Music/DJ Test - Bass Kick.wav in playlist "RB Classic Set"
python3 - "$DUAL/PIONEER/rekordbox/export.pdb" <<'PY'
import struct, sys

def dsql_str(s):
    b = s.encode("ascii")
    return bytes([((len(b) + 1) << 1) | 1]) + b

def make_page(idx, ttype, rows, flags=0x24, nxt=0x3FFFFFFF):
    pg = bytearray(4096)
    struct.pack_into("<IIIIII", pg, 0, 0, idx, ttype, nxt, 1, 0)
    pg[0x1B] = flags
    heap = 0
    offs = []
    for r in rows:
        pg[0x28 + heap:0x28 + heap + len(r)] = r
        offs.append(heap)
        heap += (len(r) + 3) & ~3
    nr = len(rows)
    if nr > 0:
        groups = (nr + 15) // 16
        free_sz = (4096 - 0x28) - groups * 36 - heap
        pg[0x18] = nr & 0xFF
        pg[0x19] = (nr >> 8) & 0x1F
        struct.pack_into("<HHH", pg, 0x1C, free_sz, heap, nr)
        for g in range(groups):
            gend = 4096 - g * 36
            pres = 0
            for slot in range(16):
                ri = g * 16 + slot
                if ri < nr:
                    struct.pack_into("<H", pg, gend - 2 - slot * 2, offs[ri])
                    pres |= (1 << slot)
            struct.pack_into("<HH", pg, gend - 36, 0, pres)
    return bytes(pg)

# Track row: id=42, genuine RB anlz_path sentinel, title="RB Original Kick"
tr = bytearray(0x88)
struct.pack_into("<HH", tr, 0x00, 0x0024, 0)
struct.pack_into("<I", tr, 0x08, 44100)
struct.pack_into("<I", tr, 0x30, 1411)
struct.pack_into("<I", tr, 0x38, 12600)
struct.pack_into("<I", tr, 0x48, 42)
struct.pack_into("<H", tr, 0x54, 6)
struct.pack_into("<H", tr, 0x5A, 0x0001)
strs = [""]*14 + ["/PIONEER/USBANLZ/P077/DEADBEEF/ANLZ0000.DAT", "2026-01-01", "", "RB Original Kick", "", "DJ Test - Bass Kick.wav", "/Music/DJ Test - Bass Kick.wav"]
for i, s in enumerate(strs):
    struct.pack_into("<H", tr, 0x5E + i * 2, len(tr))
    tr += dsql_str(s)

pl_row = struct.pack("<IIIII", 0, 0, 1, 7, 0) + dsql_str("RB Classic Set")
pe_row = struct.pack("<III", 1, 42, 7)

pages = [bytearray(4096)] # page 0 header
first, last, empty = [0]*20, [0]*20, [0]*20
for t in range(20):
    rows = []
    if t == 0: rows = [bytes(tr)]
    elif t == 7: rows = [pl_row]
    elif t == 8: rows = [pe_row]
    if rows:
        dp = len(pages); ep = dp + 1
        pages.append(make_page(dp, t, rows, 0x24, ep))
        pages.append(make_page(ep, t, [], 0x64))
        first[t], last[t], empty[t] = dp, dp, ep
    else:
        ep = len(pages)
        pages.append(make_page(ep, t, [], 0x64))
        first[t], last[t], empty[t] = ep, ep, ep

struct.pack_into("<IIIIIII", pages[0], 0, 0, 4096, 20, len(pages), 1, 1, 0)
for t in range(20):
    struct.pack_into("<IIII", pages[0], 0x1C + t * 16, t, empty[t], first[t], last[t])

with open(sys.argv[1], "wb") as f:
    for pg in pages:
        f.write(pg)
PY

DUAL_BEFORE="$(cd "$DUAL" && find . -type f -print0 | sort -z | xargs -0 sha256sum)"

# 6e-1: Run zero-write merge into shadow (NO markers needed!)
RC=0; "$BIN" "$DUAL" --out-root "$DUAL_SH" --quiet || RC=$?
test "$RC" -eq 0 || { echo "FAIL: dual zero-write merge should exit 0, got $RC" >&2; exit 1; }

# Verify physical drive is 100% untouched bit-for-bit!
DUAL_AFTER="$(cd "$DUAL" && find . -type f -print0 | sort -z | xargs -0 sha256sum)"
test "$DUAL_BEFORE" = "$DUAL_AFTER" || { echo "FAIL: dual zero-write merge modified physical drive!" >&2; exit 1; }
test ! -e "$DUAL/PIONEER/rekordbox/export.pdb.rb_orig" || { echo "FAIL: should NOT create export.pdb.rb_orig!" >&2; exit 1; }
test ! -e "$DUAL/PIONEER/rekordbox/.dualbootdenonengine_generated" || { echo "FAIL: should NOT write marker on physical drive!" >&2; exit 1; }

# Verify merged shadow export.pdb contains BOTH Rekordbox AND Engine DJ libraries with zero duplicates
"$BIN" --verify "$DUAL_SH/PIONEER/rekordbox/export.pdb" >/dev/null
python3 - "$DUAL_SH/PIONEER/rekordbox/export.pdb" <<'PY'
import struct, sys

data = open(sys.argv[1], "rb").read()
def read_dsql_str(row, off):
    lead = row[off]
    if lead == 0x90:
        ln = struct.unpack_from("<H", row, off + 1)[0]
        return row[off + 4:off + ln].decode("utf-16-le", "strict")
    ln = lead >> 1
    return row[off + 1:off + ln].decode("ascii", "strict")

def iter_rows(tidx):
    tt, ec, fp, lp = struct.unpack_from("<IIII", data, 28 + tidx * 16)
    p = fp
    while p != 0 and p != ec:
        pg = data[p * 4096:(p + 1) * 4096]
        _g, _i, _t, nxt = struct.unpack_from("<IIII", pg, 0)
        if (pg[27] & 0x40) == 0:
            nr = pg[24] | ((pg[25] & 0x1F) << 8)
            for ri in range(nr):
                gbase = 4096 - 36 * ((ri // 16) + 1)
                slot = ri % 16
                if not (struct.unpack_from("<H", pg, gbase + 2)[0] & (1 << slot)): continue
                roff = struct.unpack_from("<H", pg, gbase + 34 - slot * 2)[0]
                yield pg[40 + roff:]
        if p == lp or nxt == 0: break
        p = nxt

tracks = {}
for row in iter_rows(0):
    tid = struct.unpack_from("<I", row, 0x48)[0]
    offs = struct.unpack_from("<21H", row, 0x5E)
    title = read_dsql_str(row, offs[17])
    anlz = read_dsql_str(row, offs[14])
    fpath = read_dsql_str(row, offs[20])
    assert fpath not in tracks, f"duplicate track in merged pdb: {fpath}"
    tracks[fpath] = (tid, title, anlz)

assert len(tracks) == 2, f"expected 2 merged tracks (no duplicates), got {tracks}"
assert tracks["/Music/DJ Test - Bass Kick.wav"][1] == "RB Original Kick"
assert tracks["/Music/DJ Test - Bass Kick.wav"][2] == "/PIONEER/USBANLZ/P077/DEADBEEF/ANLZ0000.DAT", "must preserve genuine RB anlz_path!"

playlists = {}
for row in iter_rows(7):
    parent_id, _u, sort_order, pid, is_f = struct.unpack_from("<IIIII", row, 0)
    playlists[read_dsql_str(row, 20)] = (pid, parent_id, is_f)

assert "RB Classic Set" in playlists and playlists["RB Classic Set"][1] == 0
assert "Engine DJ" in playlists and playlists["Engine DJ"][1] == 0 and playlists["Engine DJ"][2] == 4
assert "Kluby 2025" in playlists and playlists["Kluby 2025"][1] == playlists["Engine DJ"][0] and playlists["Kluby 2025"][2] == 4
assert "Peak Hour Set" in playlists and playlists["Peak Hour Set"][1] == playlists["Kluby 2025"][0]
print(f"  merged playlists: {playlists}")
PY
# Verify Rekordbox track was NOT re-analyzed into shadow USBANLZ
test ! -d "$DUAL_SH/PIONEER/USBANLZ/P011" || { echo "FAIL: re-analyzed genuine Rekordbox track into shadow!" >&2; exit 1; }

# 6e-2: Rekordbox-only drive (no m.db, no loose tracks) with --out-root -> fast-path exit 2, zero shadow pdb
RBONLY="$TMP/rbonly"
RBONLY_SH="$TMP/rbonly_shadow"
mkdir -p "$RBONLY/PIONEER/rekordbox" "$RBONLY/Music"
cp "$DUAL/PIONEER/rekordbox/export.pdb" "$RBONLY/PIONEER/rekordbox/export.pdb"
cp "$USB/Music/DJ Test - Bass Kick.wav" "$RBONLY/Music/"
RC=0; "$BIN" "$RBONLY" --out-root "$RBONLY_SH" --quiet || RC=$?
test "$RC" -eq 2 || { echo "FAIL: RB-only shadow fast-path should exit 2, got $RC" >&2; exit 1; }
test ! -f "$RBONLY_SH/PIONEER/rekordbox/export.pdb" || { echo "FAIL: RB-only created unnecessary shadow export.pdb!" >&2; exit 1; }
echo "  zero-write dual-library merge & RB-only fast-path PASSED"

# 6f. Opt-out markers
for mk in DUALBOOTDENONENGINE-WAVE-OFF ENGINEX-RB-OFF; do
    OPUSB="$TMP/opt_$mk"
    mkdir -p "$OPUSB/Music"
    cp "$USB/Music/DJ Test - Bass Kick.wav" "$OPUSB/Music/"
    : > "$OPUSB/$mk"
    RC=0; "$BIN" "$OPUSB" --quiet || RC=$?
    test "$RC" -eq 2 || { echo "FAIL: expected exit 2 with $mk, got $RC" >&2; exit 1; }
    test ! -d "$OPUSB/PIONEER" || { echo "FAIL: created PIONEER dir despite $mk!" >&2; exit 1; }
done

echo "ALL eng2rb TESTS PASSED!"
