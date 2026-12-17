"""Host-only structural checks. Run from a fresh build via make smoke."""
from pathlib import Path
from subprocess import check_output
import hashlib
import zlib
import sys

if not __debug__:
    sys.exit("assertions required")


def get(file, path, prop, fmt="s"):
    return check_output(["fdtget", "-t", fmt, file, path, prop], text=True).strip()


def inspect(file, parts):
    label = "RAM-DIAG" if file == "rescue.fit.lab" else "LAB-" + file[0]
    assert get(file, "/configurations/config-1", "description") == "OpenWrt XR1710G-" + label
    assert get(file, "/configurations", "default") == "config-1"
    for index, (role, name, source) in enumerate(parts):
        assert get(file, "/configurations/config-1", role) == name
        node = "/images/" + name
        blob = Path(source).read_bytes()
        if file == "rescue.fit.lab":
            check_output(["dumpimage", "-T", "flat_dt", "-p", str(index),
                          "-o", "check.part", file])
            assert Path("check.part").read_bytes() == blob
        else:
            pos = int(get(file, node, "data-position", "u"))
            assert pos % 4096 == 0
            assert int(get(file, node, "data-size", "u")) == len(blob)
            with open(file, "rb") as f:
                f.seek(pos)
                assert f.read(len(blob)) == blob
        for n, alg, digest in [(1, "crc32", zlib.crc32(blob).to_bytes(4, "big")),
                               (2, "sha256", hashlib.sha256(blob).digest())]:
            sub = node + "/hash-" + str(n)
            assert get(file, sub, "algo") == alg
            assert bytes(map(int, get(file, sub, "value", "bu").split())) == digest
    print(file, "config, payload, CRC32 and SHA256 OK")


def modes(image):
    lines = check_output(["unsquashfs4", "-lln", image], text=True).splitlines()
    result = {}
    for line in lines:
        head, sep, item = line.partition("squashfs-root")
        if sep:
            key, _, target = item.partition(" -> ")
            result[key] = (head.split()[:2], target)
    return result


kernel = ("kernel", "kernel-1", "kernel-1")
inspect("rescue.fit.lab", [kernel, ("ramdisk", "initrd-1", "rescue.cpio"),
                           ("fdt", "fdt-1", "rescue.dtb")])
assert get("rescue.dtb", "/soc/spi@1fa10000", "status") == "disabled"
assert b"XR-RAM-PID1-READY" not in Path("rescue.cpio").read_bytes()
for slot in "ab":
    dt = slot.upper() + ".dtb"
    inspect(slot.upper()+".fit.lab", [kernel, ("fdt", "fdt-1", dt),
                                      ("loadables", "rootfs-1", "system.pagesync")])
    node = "/soc/spi@1fa10000/nand@0/partitions/partition@700000/volumes/ubi-volume-fit"
    # Linux 6.18 compares only vol->name_len bytes, so "fit" also matches "fit_a".
    assert get(dt, node, "volid", "u") == {"a": "6", "b": "8"}[slot]
    assert get(dt, node, "volname") == "fit_" + slot
    assert get(dt, node, "phandle", "x") == get(dt, "/chosen", "rootdisk", "x")
    assert get(dt, "/chosen", "xr-slot") == slot
    args = get(dt, "/chosen", "bootargs").split()
    for k, v in [("ubi.block", "0,fit_"+slot), ("fstools_overlay_name", "data_"+slot)]:
        assert [s for s in args if s.startswith(k+"=")] == [k+"="+v]
a, b = modes("rootfs-1"), modes("system.sq")
extra = set()
if sys.argv[1:] in (["--t5"], ["--prod"]):
    extra = {"/usr/sbin/xr-trial", "/etc/init.d/xr-trial", "/etc/rc.d/S97xr-trial",
             "/etc/xr-ab.pub", "/etc/xr-health.pub"}
    if sys.argv[1:] == ["--prod"]:
        extra |= {
            "/usr/sbin/xr-ab",
            "/usr/libexec/rpcd/luci.xr_ab",
            "/usr/share/luci/menu.d/luci-app-xr-ab.json",
            "/usr/share/rpcd/acl.d/luci-app-xr-ab.json",
            "/www/luci-static/resources/view/xr_ab",
            "/www/luci-static/resources/view/xr_ab/upgrade.js",
        }
    assert b["/etc/rc.d/S97xr-trial"][1] == "../init.d/xr-trial"
    for path in extra - {"/etc/rc.d/S97xr-trial"}:
        assert b[path][0][1] == "0/0"
        if path == "/www/luci-static/resources/view/xr_ab":
            assert b[path][0][0] == "drwxr-xr-x"
        elif path.endswith((".pub", ".json", ".js")):
            assert b[path][0][0] == "-rw-r--r--"
        else:
            assert b[path][0][0] == "-rwxr-xr-x"
assert b.keys() - a.keys() == extra and a.keys() <= b.keys() and len(a)>100
blocked = {"/sbin/sysupgrade", "/sbin/firstboot", "/sbin/factoryreset", "/usr/sbin/fw_setenv",
           "/usr/libexec/rpcd/luci.airoha_factory", "/usr/libexec/rpcd/luci.airoha_recovery"}
assert {k for k in a if a[k] != b[k]} == blocked
assert all(b[k][1] == "/bin/false" for k in blocked)
print(len(a), "paths checked, six legacy entry points replaced; additions:", sorted(extra))
