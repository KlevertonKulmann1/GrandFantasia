#!/usr/bin/env python3
"""
Idempotently patches GrandFantasia.exe to load CelestiaExt.dll at startup
before WinMainCRTStartup (0x4e20c8) via a tiny .cext PE section.

If CelestiaExt.dll is absent, LoadLibraryA returns NULL and execution
continues normally to 0x4e20c8 without crashing.
"""

import argparse
import struct
from pathlib import Path

IMAGE_BASE = 0x400000
ORIG_ENTRY_RVA = 0x000E20C8
ORIG_ENTRY_VA = IMAGE_BASE + ORIG_ENTRY_RVA
IAT_LOAD_LIBRARY_A_VA = 0x00CA9360

ORIG_NUM_SECTIONS = 5
ORIG_SIZE_OF_IMAGE = 0x009F7000
ORIG_LAST_SEC_VADDR = 0x009EF000
ORIG_LAST_SEC_RAW = 0x009C4600
ORIG_LAST_SEC_RSIZE = 0x00007E00

CEXT_NAME = b".cext\x00\x00\x00"
CEXT_VADDR = 0x009F7000
CEXT_VSIZE = 0x00000100
CEXT_RAW = ORIG_LAST_SEC_RAW + ORIG_LAST_SEC_RSIZE  # 0x9CC400
CEXT_RSIZE = 0x00000200
CEXT_CHARS = 0x60000020  # CNT_CODE | MEM_EXECUTE | MEM_READ

DLL_NAME = b"CelestiaExt.dll\x00"
DLL_STR_OFFSET = 0x20
DLL_STR_VA = IMAGE_BASE + CEXT_VADDR + DLL_STR_OFFSET


def build_stub() -> bytes:
    stub_va = IMAGE_BASE + CEXT_VADDR
    jmp_site_va = stub_va + 11
    jmp_rel32 = ORIG_ENTRY_VA - (jmp_site_va + 5)

    code = bytearray()
    code += b"\x68" + struct.pack("<I", DLL_STR_VA)             # push 0xdf7020
    code += b"\xFF\x15" + struct.pack("<I", IAT_LOAD_LIBRARY_A_VA)  # call [LoadLibraryA]
    code += b"\xE9" + struct.pack("<i", jmp_rel32)             # jmp 0x4e20c8

    sec = bytearray(CEXT_RSIZE)
    sec[0:len(code)] = code
    sec[DLL_STR_OFFSET:DLL_STR_OFFSET + len(DLL_NAME)] = DLL_NAME
    return bytes(sec)


def read_pe_offsets(data: bytes):
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe_off:pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Invalid PE signature")
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    opt_off = pe_off + 24
    sec_off = opt_off + opt_size
    entry_rva = struct.unpack_from("<I", data, opt_off + 16)[0]
    size_of_image = struct.unpack_from("<I", data, opt_off + 56)[0]
    size_of_headers = struct.unpack_from("<I", data, opt_off + 60)[0]
    return pe_off, opt_off, sec_off, num_sec, entry_rva, size_of_image, size_of_headers


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "exe",
        nargs="?",
        default=str(Path(__file__).resolve().parent.parent / "GrandFantasia.exe"),
        help="Path to GrandFantasia.exe",
    )
    parser.add_argument("--check", action="store_true", help="Only check status")
    parser.add_argument("--revert", action="store_true", help="Revert .cext loader patch")
    args = parser.parse_args()

    exe_path = Path(args.exe)
    data = bytearray(exe_path.read_bytes())
    pe_off, opt_off, sec_off, num_sec, entry_rva, size_of_image, size_of_headers = read_pe_offsets(data)

    is_patched = (
        num_sec == ORIG_NUM_SECTIONS + 1
        and entry_rva == CEXT_VADDR
        and size_of_image == CEXT_VADDR + 0x1000
        and data[sec_off + ORIG_NUM_SECTIONS * 40:sec_off + ORIG_NUM_SECTIONS * 40 + 8] == CEXT_NAME
    )

    if args.check:
        print(f"status: {'patched' if is_patched else 'unpatched'} (num_sec={num_sec}, entry={hex(entry_rva)})")
        return

    if args.revert:
        if not is_patched:
            print("Already unpatched.")
            return
        struct.pack_into("<H", data, pe_off + 6, ORIG_NUM_SECTIONS)
        struct.pack_into("<I", data, opt_off + 16, ORIG_ENTRY_RVA)
        struct.pack_into("<I", data, opt_off + 56, ORIG_SIZE_OF_IMAGE)
        new_sec_off = sec_off + ORIG_NUM_SECTIONS * 40
        data[new_sec_off:new_sec_off + 40] = b"\x00" * 40
        del data[CEXT_RAW:]
        exe_path.write_bytes(data)
        print("Reverted .cext loader patch.")
        return

    if is_patched:
        print("Already patched with .cext loader.")
        return

    assert num_sec == ORIG_NUM_SECTIONS, f"Unexpected num_sec={num_sec}"
    assert entry_rva == ORIG_ENTRY_RVA, f"Unexpected entry_rva={hex(entry_rva)}"
    assert size_of_image == ORIG_SIZE_OF_IMAGE, f"Unexpected size_of_image={hex(size_of_image)}"
    assert len(data) == CEXT_RAW, f"Unexpected file size={hex(len(data))}"

    new_sec_off = sec_off + ORIG_NUM_SECTIONS * 40
    assert new_sec_off + 40 <= size_of_headers, "Not enough header slack for .cext section"
    assert data[new_sec_off:new_sec_off + 40] == b"\x00" * 40, "Header slack not empty"

    # Write new section header
    sec_hdr = struct.pack(
        "<8sIIIIIIHHI",
        CEXT_NAME,
        CEXT_VSIZE,
        CEXT_VADDR,
        CEXT_RSIZE,
        CEXT_RAW,
        0, 0, 0, 0,
        CEXT_CHARS,
    )
    data[new_sec_off:new_sec_off + 40] = sec_hdr
    struct.pack_into("<H", data, pe_off + 6, ORIG_NUM_SECTIONS + 1)
    struct.pack_into("<I", data, opt_off + 16, CEXT_VADDR)
    struct.pack_into("<I", data, opt_off + 56, CEXT_VADDR + 0x1000)

    data += build_stub()
    exe_path.write_bytes(data)
    print(f"Patched {exe_path} successfully (.cext at VA {hex(IMAGE_BASE + CEXT_VADDR)} -> {hex(ORIG_ENTRY_VA)}).")


if __name__ == "__main__":
    main()
