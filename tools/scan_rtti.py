"""
Step 2.1: Scan decompressed ARM9 binary for Metrowerks/Itanium C++ RTTI
(typeinfo structs, inheritance hierarchy, and vtables).

ARM9 is loaded at RAM base 0x02000000.
In the Itanium C++ ABI used by CodeWarrior for Nintendo DS:
  1. Mangled class name string lives at `name_addr` (e.g. "N7Battles3Sim10SimulationE\\0").
  2. type_info struct at `ti_addr`:
       +0x00: vtable pointer of __class_type_info / __si_class_type_info / __vmi_class_type_info
       +0x04: name_addr
       +0x08: base_ti_addr (for __si_class_type_info single inheritance)
  3. Primary vtable at `vt_addr`:
       vt_addr - 8: offset_to_top (usually 0)
       vt_addr - 4: ti_addr
       vt_addr + 0, +4, ...: virtual function pointers (ARM or Thumb; Thumb has bit 0 set)
"""

import json
import re
import struct
from pathlib import Path

BASE_ADDR = 0x02000000
ARM9_PATH = Path("extracted/bin/arm9_decomp.bin")
OUT_JSON = Path("extracted/rtti_vtables.json")


def demangle_nested(mangled: str) -> str:
    """Demangle Itanium nested names like N7Battles3Sim10SimulationE -> Battles::Sim::Simulation."""
    if not (mangled.startswith("N") and mangled.endswith("E")):
        return mangled
    i = 1
    parts = []
    end = len(mangled) - 1
    while i < end:
        m = re.match(r"(\d+)", mangled[i:end])
        if not m:
            return mangled
        length = int(m.group(1))
        i += len(m.group(1))
        if i + length > end:
            return mangled
        parts.append(mangled[i : i + length])
        i += length
    return "::".join(parts)


def is_code_ptr(val: int, ram_end: int) -> bool:
    """Check if a 32-bit value looks like a valid ARM or Thumb code pointer in ARM9."""
    if val == 0:
        return False
    # Allow ARM9 main RAM or ITCM (0x01FF8000..0x02000000) or overlay region
    if BASE_ADDR <= val < ram_end:
        # ARM instructions are 4-byte aligned; Thumb pointers have bit 0 set (odd, 2-byte aligned)
        return (val & 3) == 0 or (val & 1) == 1
    if 0x01FF8000 <= val < 0x02000000:
        return (val & 3) == 0 or (val & 1) == 1
    return False


def main() -> None:
    data = ARM9_PATH.read_bytes()
    size = len(data)
    ram_end = BASE_ADDR + size
    print(f"Loaded {ARM9_PATH} ({size:,} bytes, RAM 0x{BASE_ADDR:08X}..0x{ram_end:08X})")

    # Build a fast inverted index: 32-bit little-endian value -> list of file offsets (4-byte aligned)
    ptr_refs: dict[int, list[int]] = {}
    for off in range(0, size - 3, 4):
        val = struct.unpack_from("<I", data, off)[0]
        if BASE_ADDR <= val < ram_end:
            ptr_refs.setdefault(val, []).append(off)

    # 1. Find all nested Itanium RTTI name strings (N<len><ident>...E\0)
    name_entries: dict[int, tuple[str, str]] = {}  # name_addr -> (mangled, demangled)
    for m in re.finditer(rb"N(?:\d+[A-Za-z_][A-Za-z0-9_]*)+E\x00", data):
        mangled = m.group()[:-1].decode("ascii")
        demangled = demangle_nested(mangled)
        if demangled != mangled:
            name_addr = BASE_ADDR + m.start()
            name_entries[name_addr] = (mangled, demangled)

    print(f"Found {len(name_entries)} mangled C++ RTTI name strings")

    # 2. Locate type_info structs: references to `name_addr` stored at [ti_off + 4]
    ti_by_addr: dict[int, dict] = {}
    for name_addr, (mangled, demangled) in name_entries.items():
        for ref_off in ptr_refs.get(name_addr, []):
            ti_off = ref_off - 4
            if ti_off < 0:
                continue
            ti_vtable = struct.unpack_from("<I", data, ti_off)[0]
            if not (BASE_ADDR <= ti_vtable < ram_end):
                continue
            ti_addr = BASE_ADDR + ti_off
            ti_by_addr[ti_addr] = {
                "mangled": mangled,
                "name": demangled,
                "name_addr": name_addr,
                "typeinfo_addr": ti_addr,
                "typeinfo_vtable": ti_vtable,
                "base_typeinfo_addr": None,
                "base_name": None,
                "vtables": [],
            }

    print(f"Matched {len(ti_by_addr)} C++ type_info structs")

    # Identify __si_class_type_info vtable so we can read single-inheritance base pointers cleanly
    si_vtables = set()
    for ti in ti_by_addr.values():
        if ti["name"] == "__cxxabiv1::__si_class_type_info":
            # Its own vtable points to ti_addr at [vt - 4]
            for ref_off in ptr_refs.get(ti["typeinfo_addr"], []):
                si_vtables.add(BASE_ADDR + ref_off + 4)

    # Resolve single-inheritance parent class if [ti_off + 8] points to another known type_info
    for ti_addr, ti in ti_by_addr.items():
        ti_off = ti_addr - BASE_ADDR
        if ti_off + 12 <= size:
            maybe_base = struct.unpack_from("<I", data, ti_off + 8)[0]
            if maybe_base in ti_by_addr:
                ti["base_typeinfo_addr"] = maybe_base
                ti["base_name"] = ti_by_addr[maybe_base]["name"]

    # 3. Locate vtables: references to `ti_addr` where [ref_off - 4] is offset_to_top (usually 0 or small negative)
    #    and [ref_off + 4] begins a sequence of valid ARM/Thumb code pointers!
    total_vtables = 0
    total_vfuncs = 0
    for ti_addr, ti in ti_by_addr.items():
        for ref_off in ptr_refs.get(ti_addr, []):
            if ref_off < 4 or ref_off + 8 > size:
                continue
            # Exclude references that are actually another type_info's base_class pointer!
            if (BASE_ADDR + ref_off - 8) in ti_by_addr:
                continue
            offset_to_top = struct.unpack_from("<i", data, ref_off - 4)[0]
            if not (-0x1000 <= offset_to_top <= 0):
                continue

            vt_off = ref_off + 4
            vt_addr = BASE_ADDR + vt_off
            funcs = []
            cur = vt_off
            while cur + 4 <= size and len(funcs) < 128:
                # Stop if another vtable's offset_to_top / typeinfo begins here
                if cur + 8 <= size:
                    next_val = struct.unpack_from("<I", data, cur + 4)[0]
                    if next_val in ti_by_addr:
                        break
                fn = struct.unpack_from("<I", data, cur)[0]
                if not is_code_ptr(fn, ram_end):
                    break
                # Stop if fn points to another typeinfo or string region (non-code)
                if fn in ti_by_addr or fn in name_entries:
                    break
                funcs.append(fn)
                cur += 4

            if funcs:
                ti["vtables"].append({
                    "vtable_addr": vt_addr,
                    "offset_to_top": offset_to_top,
                    "functions": funcs,
                })
                total_vtables += 1
                total_vfuncs += len(funcs)

    classes = sorted(ti_by_addr.values(), key=lambda c: c["name"])
    with_vt = [c for c in classes if c["vtables"]]

    # Topological sort: base classes before derived classes so inherited vfunc slots
    # keep their owning base class name instead of being overwritten by subclasses.
    by_name = {c["name"]: c for c in classes}
    depth_cache: dict[str, int] = {}

    def get_depth(name: str, seen: set[str]) -> int:
        if name in depth_cache:
            return depth_cache[name]
        if name in seen or name not in by_name:
            return 0
        seen.add(name)
        base = by_name[name]["base_name"]
        d = (1 + get_depth(base, seen)) if base else 0
        depth_cache[name] = d
        return d

    ordered = sorted(classes, key=lambda c: (get_depth(c["name"], set()), c["name"]))

    OUT_JSON.write_text(json.dumps(ordered, indent=2), encoding="utf-8")

    out_tsv = OUT_JSON.with_suffix(".tsv")
    tsv_lines = ["name\tbase_name\ttypeinfo_addr\tvtable_addr\tfunctions"]
    for c in ordered:
        vt_addr = c["vtables"][0]["vtable_addr"] if c["vtables"] else 0
        fns = ",".join(f"0x{fn:08X}" for fn in c["vtables"][0]["functions"]) if c["vtables"] else ""
        tsv_lines.append(
            f"{c['name']}\t{c['base_name'] or ''}\t0x{c['typeinfo_addr']:08X}\t0x{vt_addr:08X}\t{fns}"
        )
    out_tsv.write_text("\n".join(tsv_lines) + "\n", encoding="utf-8")

    print(f"Found {total_vtables} vtables across {len(with_vt)}/{len(classes)} classes ({total_vfuncs} virtual method slots)")
    print(f"Saved full catalog to {OUT_JSON} and {out_tsv}\n")

    print("=== Sample Battles::Sim classes with vtables & inheritance ===")
    shown = 0
    for c in with_vt:
        if c["name"].startswith("Battles::Sim::") and shown < 15:
            vt = c["vtables"][0]
            base_str = f" : {c['base_name']}" if c["base_name"] else ""
            print(f"  {c['name']}{base_str}")
            print(f"     typeinfo=0x{c['typeinfo_addr']:08X}  vtable=0x{vt['vtable_addr']:08X}  ({len(vt['functions'])} virtual methods)")
            shown += 1

    print("\n=== Sample Battles::User classes with vtables & inheritance ===")
    shown = 0
    for c in with_vt:
        if c["name"].startswith("Battles::User::") and shown < 10:
            vt = c["vtables"][0]
            base_str = f" : {c['base_name']}" if c["base_name"] else ""
            print(f"  {c['name']}{base_str}")
            print(f"     typeinfo=0x{c['typeinfo_addr']:08X}  vtable=0x{vt['vtable_addr']:08X}  ({len(vt['functions'])} virtual methods)")
            shown += 1


if __name__ == "__main__":
    main()
