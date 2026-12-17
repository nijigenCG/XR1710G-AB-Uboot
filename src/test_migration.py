"""Offline XR1710G fixture checks. No device operations or flash commands."""
from pathlib import Path
from struct import unpack_from
import subprocess
from hashlib import sha256
import stat
import zlib

if not __debug__:
    raise SystemExit("assertions required")

LEB = 126976
u32 = lambda b, p: unpack_from("<I", b, p)[0]
u64 = lambda b, p: unpack_from("<Q", b, p)[0]


def inspect(blob, limit):
    # Read only fresh, uncompressed mkfs.ubifs images, never live journal data.
    assert len(blob) % LEB == 0
    assert unpack_from("<4I", blob, 32) == (2048, LEB, len(blob)//LEB, limit)
    assert len(blob)//LEB <= limit
    inos, names, pages = {}, {}, {}
    main = (3 + sum(unpack_from("<3I", blob, 56))) * LEB
    pos = 0
    while True:
        pos = blob.find(bytes.fromhex("31181006"), pos)
        if pos < 0:
            break
        if pos % 8:
            pos += 1
            continue
        n = u32(blob, pos+16)
        assert 24 <= n <= LEB-pos%LEB
        node = blob[pos:pos+n]
        assert (zlib.crc32(node[8:]) ^ 0xffffffff) == u32(node, 4)
        kind = node[20]
        if pos >= main and kind in (0, 1, 2):
            ino = u32(node, 24)
            if kind == 0:
                assert ino not in inos and u64(node, 96) == 0
                inos[ino] = node
            elif kind == 1:
                block = u32(node, 28) & 0x1fffffff
                assert (ino, block) not in pages and node[44:46] == bytes(2)
                assert len(node)-48 == u32(node, 40)
                pages[ino, block] = node[48:]
            else:
                key = (ino, node[56:-1].decode())
                assert key not in names
                names[key] = u64(node, 40)
        pos += n

    def lookup(path):
        ino = 1
        for part in Path(path).parts:
            ino = names[ino, part]
        return ino, inos[ino]

    for path in ("upper", "upper/etc"):
        assert u32(lookup(path)[1], 104) == stat.S_IFDIR | 0o755
    marker = lookup(".fs_state")[1]
    assert stat.S_ISLNK(u32(marker, 104)) and marker[160:] == b"2"
    assert stat.S_ISDIR(u32(lookup("work")[1], 104))
    defaults = list(Path("root/etc/uci-defaults").iterdir())
    assert len(defaults) == 34
    for item in defaults:
        node = lookup("upper/etc/uci-defaults/"+item.name)[1]
        assert stat.S_ISCHR(u32(node, 104)) and node[160:] == bytes(8)
    selected = [f for f in Path("fixture/etc").rglob("*") if f.is_file()]
    assert len(selected) == 21
    for src in selected:
        ino, node = lookup("upper/"+str(src.relative_to("fixture")))
        assert stat.S_ISREG(u32(node, 104))
        if limit == 793:
            assert stat.S_IMODE(u32(node, 104)) == 0o600
        size = u64(node, 48)
        data = b"".join(pages[ino, i] for i in range((size+4095)//4096))
        assert size == len(data) and data == src.read_bytes()
    return blob[108:124]


def preflight():
    # One board, no assumptions about spare blocks on another unit.
    assert sha256(Path("old/chainloader.readback").read_bytes()).hexdigest() == (
        "51c27e038b1e5d51e5559693846fdae7cc6d9d8f3d3f7e847bc0444db5c18e5b")
    assert sha256(Path("old/fit.readback").read_bytes()).hexdigest() == (
        "0549389a275802868b206ee109de9b3dc2f94ef81fce74f906261640443717e7")
    for name in ("ubootenv", "ubootenv2"):
        assert Path("old",name+".readback").read_bytes() == b"\xff"*(9*LEB)
    uuids = set()
    for name, limit in (("compact",256), ("data_a",793), ("data_b",793)):
        data = Path(name+".ubifs").read_bytes()
        uuids.add(inspect(data,limit))
        for offset in (44, data.index(b".fs_state"), data.index(b"03_wireless")):
            bad = bytearray(data)
            bad[offset] ^= 1
            try:
                inspect(bad,limit)
            except (AssertionError, KeyError):
                continue
            raise ValueError("accepted damaged UBIFS")
        print("PASS",name,"21 files, 34 whiteouts, ready link, CRC, 3 corruptions")
    assert len(uuids) == 3
    expected = {
        "fit": "468116fd6599e6752bee48453eae891f6fff19b8ee02e0b3d39ec8426cdb672b",
        "fit_a": "8f00e81f0909065758ec4dfe9b171291ad807b17501e9d7ebf283a12afd4b2a3",
        "fit_b": "02566f95bda48d121c1daa5049057c352765f8d0e0ddef77e6349d8af17e82ab",
        "test.pem": "019806e1f9c64bd25356a694c3c32a2228acf083274ca172852a636412806f75",
    }
    for name, digest in expected.items():
        assert sha256(Path("lab",name).read_bytes()).hexdigest() == digest
    subprocess.run(["/usr/bin/openssl", "pkeyutl", "-verify", "-pubin", "-inkey",
                    "test.pem", "-rawin", "-in", "SHA256SUMS", "-sigfile",
                    "SHA256SUMS.sig"], cwd="lab", check=True)
    subprocess.run(["sha256sum", "-c", "SHA256SUMS"], cwd="lab", check=True)
    for name, size in (("fit",32),("fit_a",64),("fit_b",64)):
        assert 4096 <= Path("lab",name).stat().st_size <= size*1024**2
    assert 3229 - (256+265+529*2+793*2) == 64



def transition():
    # Preserve the board's 0x2100-byte wrapper and unused partition tail.
    # Only the payload length starting at 0x2100 comes from the lab FIT.
    old = Path("old/chainloader.readback").read_bytes()
    fit = Path("lab/uboot-ram.fit.lab").read_bytes()
    assert sha256(fit).hexdigest() == "07b6f5b8de85b5f5db915b4a508c98d159296a2e667e987878c9d1ea48cc4241"
    assert len(old) == 1048576 and len(fit) <= 0xfdf00
    magic, hdr, _, size, _, _, crc = unpack_from(">7I", old)
    assert magic == 0x27051956 and size+64 <= 0x2100
    assert zlib.crc32(old[:4]+bytes(4)+old[8:64]) == hdr
    assert zlib.crc32(old[64:64+size]) == crc
    assert unpack_from(">II", fit) == (0xd00dfeed, len(fit))
    assert b"U-Boot 2026.07-xr-ab-t5" in fit
    assert b"bootcmd=run boot_ubi || http_recovery\0" in fit
    assert b"ubi_read_production=ubi read ${loadaddr} fit\0" in fit
    out = old[:0x2100] + fit + old[0x2100+len(fit):]
    assert len(out) == len(old) and out[0x2100:][:len(fit)] == fit
    with Path("secondary.partition.lab").open("xb") as f:
        f.write(out)
    print("PASS secondary prefix CRC, factory read window, original bootcmd, tail")


def interruptions():
    # Abstract states at operation boundaries only. No NAND emulation.
    initial = {"fit":170, "ubootenv":9, "ubootenv2":9, "factory":9,
               "rootfs_data":3229, "provisioning":2}
    limit = sum(initial.values())
    todo = [("rootfs_data",256), ("r_stage",265), ("fit_a",529),
            ("data_a",793), ("fit_b",529), ("data_b",793)]
    vols = initial.copy()
    ready = set(vols)
    steps = []

    def stop():
        assert sum(vols.values()) <= limit
        for k in ("factory","provisioning","ubootenv","ubootenv2"):
            assert vols[k] == initial[k] and k in ready
        if "legacy_fit" in vols:
            assert {"fit","legacy_fit","fit_a","data_a","fit_b","data_b"} <= ready
            steps.append("R")
        elif "rootfs_data" in ready:
            assert vols["fit"] == 170 and "fit" in ready
            steps.append("legacy")
        else:
            steps.append("external")

    stop()
    del vols["rootfs_data"]
    ready.remove("rootfs_data")
    stop()
    for name, size in todo:
        vols[name] = size
        stop()
        # An interrupted update never counts as a verified volume.
        stop()
        ready.add(name)
        stop()
    assert limit - sum(vols.values()) == 64
    before = vols.copy()
    # One UBI_IOCRNVOL, not two individual renames.
    vols = {{"fit":"legacy_fit","r_stage":"fit"}.get(k,k):v for k,v in vols.items()}
    ready = set(vols)
    stop()
    restored = {{"legacy_fit":"fit","fit":"r_stage"}.get(k,k):v for k,v in vols.items()}
    assert restored == before and steps.count("external") == 3
    print("PASS",len(steps),"layout states, 3 require external RAM, reversible paired rename")


if __name__ == "__main__":
    preflight()
    transition()
    interruptions()
