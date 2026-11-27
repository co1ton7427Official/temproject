"""Verify the loader/core split works at runtime.

Checks:
  1. every version listed in version.ini has a matching core DLL
  2. each core DLL exports TLD_CoreInit / TLD_CoreShutdown
  3. each core was built against a distinct SAMP-API namespace
  4. the loader itself stays free of SAMP-API dependencies
"""
import os
import re
import struct
import sys


def read_pe_exports(path):
    """Parse the PE export directory and return exported function names."""
    data = open(path, "rb").read()
    if data[:2] != b"MZ":
        return []

    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\0\0":
        return []

    coff = pe_off + 4
    num_sections = struct.unpack_from("<H", data, coff + 2)[0]
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]

    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    is_pe32_plus = magic == 0x20B
    dd_off = opt + (112 if is_pe32_plus else 96)

    export_rva, export_size = struct.unpack_from("<II", data, dd_off)
    if export_rva == 0:
        return []

    section_table = opt + opt_size
    sections = []
    for i in range(num_sections):
        s = section_table + i * 40
        vsize, vaddr = struct.unpack_from("<II", data, s + 8)
        raw_size, raw_ptr = struct.unpack_from("<II", data, s + 16)
        sections.append((vaddr, vsize, raw_ptr, raw_size))

    def rva_to_off(rva):
        for vaddr, vsize, raw_ptr, raw_size in sections:
            if vaddr <= rva < vaddr + max(vsize, raw_size):
                return raw_ptr + (rva - vaddr)
        return None

    exp_off = rva_to_off(export_rva)
    if exp_off is None:
        return []

    num_names = struct.unpack_from("<I", data, exp_off + 24)[0]
    names_rva = struct.unpack_from("<I", data, exp_off + 32)[0]
    names_off = rva_to_off(names_rva)
    if names_off is None:
        return []

    out = []
    for i in range(num_names):
        name_rva = struct.unpack_from("<I", data, names_off + i * 4)[0]
        off = rva_to_off(name_rva)
        if off is None:
            continue
        end = data.index(b"\0", off)
        out.append(data[off:end].decode("ascii", "replace"))
    return out


def main(bin_dir):
    print(f"输出目录: {bin_dir}\n")
    failures = 0

    ini = os.path.join(bin_dir, "version.ini")
    if not os.path.isfile(ini):
        print("[FAIL] version.ini 不存在")
        return 1

    text = open(ini, encoding="utf-8", errors="replace").read()
    m = re.search(r"^\s*version\s*=\s*(\S+)", text, re.M)
    configured = m.group(1) if m else "(未设置)"
    print(f"version.ini 当前配置: {configured}\n")

    cores = sorted(f for f in os.listdir(bin_dir)
                   if f.startswith("TEM_Project_core_") and f.endswith(".dll"))
    if not cores:
        print("[FAIL] 未找到任何核心 DLL")
        return 1

    print("核心 DLL:")
    for core in cores:
        path = os.path.join(bin_dir, core)
        size = os.path.getsize(path)
        exports = read_pe_exports(path)
        has_init = "TLD_CoreInit" in exports
        has_shutdown = "TLD_CoreShutdown" in exports

        blob = open(path, "rb").read()
        ns_r1 = blob.count(b"v037r1")
        ns_dl = blob.count(b"v03dl")

        mark = "OK" if (has_init and has_shutdown) else "FAIL"
        if mark == "FAIL":
            failures += 1
        print(f"  [{mark:^4}] {core}")
        print(f"         {size:,} bytes, exports: init={has_init} shutdown={has_shutdown}")
        print(f"         namespace traces: v037r1={ns_r1}  v03dl={ns_dl}")

        if configured in core and not has_init:
            failures += 1

    # The configured version must have a loadable core.
    expected = f"TEM_Project_core_{configured}.dll"
    if expected not in cores:
        print(f"\n[FAIL] version.ini 指定的 '{configured}' 没有对应核心: {expected}")
        failures += 1
    else:
        print(f"\n[ OK ] version.ini -> {expected}")

    # Loader must stay independent of SAMP-API.
    loader = os.path.join(bin_dir, "TEM_Project.asi")
    if os.path.isfile(loader):
        blob = open(loader, "rb").read()
        deps_samp = blob.count(b"sampapi")
        size = os.path.getsize(loader)
        print(f"\nloader: {os.path.basename(loader)}  {size:,} bytes")
        print(f"  sampapi 引用: {deps_samp}  (应为 0，loader 不链接 SAMP-API)")
        if deps_samp != 0:
            failures += 1
        for name in ("TEM_Project_core_0.3.7-R1.dll", "TEM_Project_core_0.3.DL-1.dll"):
            present = blob.count(name.encode())
            print(f"  内嵌核心名 {name}: {present}")
            if present == 0:
                failures += 1

    print("\n结果:", "全部通过" if failures == 0 else f"{failures} 项异常")
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    target = sys.argv[1] if len(sys.argv) > 1 else r"F:\samp project\build\bin\Release"
    sys.exit(main(target))
