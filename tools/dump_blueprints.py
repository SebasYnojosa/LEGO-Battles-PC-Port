"""
Step 3.1: Decode and display LOC/American_English.lng, BP/Entities.ebp, and BP/Factions.fbp.
"""

import struct
from pathlib import Path


def decomp_lz11(data: bytes, off: int, length: int) -> bytes:
    dsize = data[off + 1] | (data[off + 2] << 8) | (data[off + 3] << 16)
    pos = off + 4
    if dsize == 0:
        dsize = struct.unpack_from("<I", data, pos)[0]
        pos += 4
    out = bytearray(dsize)
    op = 0
    end = off + length
    while op < dsize and pos < end:
        flags = data[pos]
        pos += 1
        for bit in range(7, -1, -1):
            if op >= dsize:
                break
            if (flags & (1 << bit)) == 0:
                out[op] = data[pos]
                op += 1
                pos += 1
            else:
                b1 = data[pos]
                pos += 1
                top = b1 >> 4
                if top == 0:
                    b2, b3 = data[pos], data[pos + 1]
                    pos += 2
                    ln = (((b1 & 0xF) << 4) | (b2 >> 4)) + 0x11
                    disp = (((b2 & 0xF) << 8) | b3) + 1
                elif top == 1:
                    b2, b3, b4 = data[pos], data[pos + 1], data[pos + 2]
                    pos += 3
                    ln = (((b1 & 0xF) << 12) | (b2 << 4) | (b3 >> 4)) + 0x111
                    disp = (((b3 & 0xF) << 8) | b4) + 1
                else:
                    b2 = data[pos]
                    pos += 1
                    ln = top + 1
                    disp = (((b1 & 0xF) << 8) | b2) + 1
                for _ in range(ln):
                    if op >= dsize:
                        break
                    out[op] = out[op - disp]
                    op += 1
    return bytes(out)


def decomp_pmoc(raw: bytes) -> bytes:
    if raw[:4] != b"PMOC":
        return raw
    _, chunks, _ = struct.unpack_from("<III", raw, 4)
    sizes = struct.unpack_from(f"<{chunks}i", raw, 16)
    pos = 16 + chunks * 4
    out = bytearray()
    for sz in sizes:
        if sz < 0:
            out.extend(raw[pos : pos + (-sz)])
            pos += -sz
        else:
            out.extend(decomp_lz11(raw, pos, sz))
            pos += sz
    return bytes(out)


def read_cstr(buf: bytes, off: int) -> str:
    if off >= len(buf):
        return ""
    end = buf.find(b"\x00", off)
    if end == -1:
        end = len(buf)
    return buf[off:end].decode("latin-1", errors="replace")


def parse_lng(path: Path) -> list[str]:
    data = path.read_bytes()
    assert data[:4] == b"LANG"
    first_off = struct.unpack_from("<I", data, 0x0C)[0]
    count = (first_off - 0x0C) // 4
    return [read_cstr(data, struct.unpack_from("<I", data, 0x0C + i * 4)[0]) for i in range(count)]


def main() -> None:
    strings = parse_lng(Path("extracted/nitrofs/LOC/American_English.lng"))
    print(f"LOC/American_English.lng : {len(strings)} strings")

    # Parse BP/Entities.ebp (551 records: Unit/Building=0x7C, Projectile=0x74, Collectible=0x70)
    arm9 = Path("extracted/bin/arm9_decomp.bin").read_bytes()
    bp_count = struct.unpack_from("<I", arm9, 0x020020B4 - 0x02000000)[0]
    ebp = decomp_pmoc(Path("extracted/nitrofs/BP/Entities.ebp").read_bytes())
    assert ebp[:4] == b"BPNZ"

    pos = 4
    rec_meta = []
    for idx in range(bp_count):
        rtype = ebp[pos + 8]
        sz = {0: 0x7C, 1: 0x74, 2: 0x70}[rtype]
        rec_meta.append((idx, rtype, pos, sz))
        pos += sz
    str_pool = ebp[pos:]

    entities = []
    for idx, rtype, off, sz in rec_meta:
        rec = ebp[off : off + sz]
        name = read_cstr(str_pool, struct.unpack_from("<I", rec, 0x00)[0])
        bp_id = struct.unpack_from("<H", rec, 0x04)[0]
        loc_id = struct.unpack_from("<H", rec, 0x06)[0]
        render_mode = rec[0x09]  # 1 = 2D Sprite, 2 = 3D Model
        speed = struct.unpack_from("<I", rec, 0x0C)[0]
        asset = read_cstr(str_pool, struct.unpack_from("<I", rec, 0x24)[0])
        display_name = strings[loc_id] if loc_id < len(strings) else ""

        entry = {
            "id": bp_id,
            "type": rtype,
            "name": name,
            "display_name": display_name,
            "render_mode": render_mode,
            "speed": speed,
            "asset": asset,
        }
        if rtype == 0:
            entry["cost"] = struct.unpack_from("<H", rec, 0x5E)[0]
            entry["build_time"] = struct.unpack_from("<H", rec, 0x60)[0]
            entry["hp"] = struct.unpack_from("<H", rec, 0x62)[0]
            entry["proj_id"] = struct.unpack_from("<H", rec, 0x66)[0]
            entry["melee_dmg"] = struct.unpack_from("<H", rec, 0x68)[0]
            entry["range"] = rec[0x6F]
            entry["is_building"] = (speed == 0xFFFFFFFF)
        entities.append(entry)

    units_cnt = sum(1 for e in entities if e["type"] == 0 and not e["is_building"])
    blds_cnt = sum(1 for e in entities if e["type"] == 0 and e["is_building"])
    proj_cnt = sum(1 for e in entities if e["type"] == 1)
    coll_cnt = sum(1 for e in entities if e["type"] == 2)
    print(f"BP/Entities.ebp          : {len(entities)} blueprints ({units_cnt} units, {blds_cnt} buildings, {proj_cnt} projectiles, {coll_cnt} collectibles)")

    print("\n=== Sample Castle Units & Buildings ===")
    print(f"{'ID':>3} {'Internal':<18} {'Display Name':<16} {'Kind':<6} {'HP':>4} {'Cost':>4} {'Rng':>3} {'Asset'}")
    print("-" * 82)
    for e in entities[:20]:
        kind = "Bldg" if e["is_building"] else ("3D" if e["render_mode"] == 2 else "2D")
        print(f"{e['id']:3d} {e['name']:<18} {e['display_name']:<16} {kind:<6} {e['hp']:4d} {e['cost']:4d} {e['range']:3d} {e['asset']}")

    # Parse BP/Factions.fbp (130 factions * 64 bytes each + string pool)
    fbp = decomp_pmoc(Path("extracted/nitrofs/BP/Factions.fbp").read_bytes())
    assert fbp[:4] == b"FANZ"
    faction_count = 130
    f_pool = fbp[4 + faction_count * 64 :]
    print(f"\nBP/Factions.fbp          : {faction_count} factions (64 B each, string pool {len(f_pool)} B)")
    print("=== Sample Factions & Rosters (first 8) ===")
    for i in range(8):
        rec = fbp[4 + i * 64 : 4 + (i + 1) * 64]
        fname = read_cstr(f_pool, struct.unpack_from("<I", rec, 0x00)[0])
        fid = rec[0x04]
        # Roster blueprint IDs start at +0x0C (26 u16 slots, 0xFFFF = empty)
        roster_ids = [x for x in struct.unpack_from("<26H", rec, 0x0C) if x != 0xFFFF and x < len(entities)]
        roster_names = [entities[x]["name"] for x in roster_ids[:6]]
        more = f" (+{len(roster_ids) - 6} more)" if len(roster_ids) > 6 else ""
        print(f"  #{fid:3d} {fname:<22} ({len(roster_ids):2d} blueprints): {', '.join(roster_names)}{more}")


if __name__ == "__main__":
    main()
