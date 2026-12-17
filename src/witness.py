"""One bounded NAS-side observation. No persistent agent or AP credentials."""
import argparse
import base64
import concurrent.futures
import ipaddress
import json
import os
from pathlib import Path
import re
import subprocess
import time
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

AP = "192.168.3.4"
NAS = "192.168.3.2"
BANDS = ((2400, 2500), (4900, 5925), (5925, 7126))
INFO = """set -e
for i in 0 1 2; do
  ubus call hostapd.phy0.$i-ap0 get_status | base64 | tr -d '\\n'; echo
  ubus call hostapd.phy0.$i-ap0 get_clients | base64 | tr -d '\\n'; echo
done"""
MAIL = "/tmp/xr-trial"


def require(value):
    if not value:
        raise ValueError("unverified observation")


def run(*args, data=None):
    return subprocess.run(args, check=True, input=data, stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, timeout=1.2).stdout


def luci():
    page = run("curl", "--noproxy", "*", "-sS", "-m", "1", "-w", "%{response_code}",
               "http://" + AP + "/cgi-bin/luci/")
    return page[-3:] in (b"200", b"403") and b"luci_password" in page and b"sysauth" in page


def wireless(ip):
    run("ping", "-I", NAS, "-n", "-c", "1", "-W", "1", ip)
    route, = json.loads(run("ip", "-j", "route", "get", ip))
    require(route.get("prefsrc") == NAS and "gateway" not in route)
    entry, = json.loads(run("ip", "-j", "neigh", "show", "to", ip, "dev", route["dev"]))
    return entry["lladdr"].lower()


def radios(lines, macs):
    require(len(lines) == 6 and len(macs) == len(set(macs)) == 3)
    for i, (low, high) in enumerate(BANDS):
        status, listing = [json.loads(base64.b64decode(v, validate=True))
                           for v in lines[2*i:2*i+2]]
        require(status["status"] == "ENABLED" and low <= status["freq"] < high)
        require(status["freq"] == listing["freq"])
        peer = {k.lower(): v for k, v in listing["clients"].items()}[macs[i]]
        require(all(peer[k] is True for k in ("auth", "assoc", "authorized")))


def authorize(challenge, expected, lines, peers, web, elapsed, key):
    require(len(challenge) == 109 and len(expected) == 77 and challenge[:77] == expected)
    require(0 <= elapsed < 0.85 and web)
    radios(lines, peers)
    return key.sign(challenge)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("socket", help="active pinned OpenSSH master for root@192.168.3.4")
    parser.add_argument("slot", choices=("a", "b"))
    parser.add_argument("ticket", help="trusted stage ticket, not supplied by the candidate")
    parser.add_argument("digest", help="independently verified FIT SHA256")
    parser.add_argument("key", type=Path)
    parser.add_argument("probes", nargs=3, help="dedicated Wi-Fi IPv4 clients, in 2.4/5/6 GHz order")
    a = parser.parse_args()
    require(re.fullmatch("[a-f0-9]{32}", a.ticket) and re.fullmatch("[a-f0-9]{64}", a.digest))
    require(len(set(a.probes)) == 3)
    for ip in a.probes:
        require(ipaddress.IPv4Address(ip) in ipaddress.IPv4Network("192.168.3.0/24")
                and ip not in (AP, NAS, "192.168.3.0", "192.168.3.255"))
    require(a.key.stat().st_uid == os.getuid() and not a.key.stat().st_mode & 0o077)
    key = serialization.load_pem_private_key(a.key.read_bytes(), None)
    require(isinstance(key, Ed25519PrivateKey))
    expected = b"XR-ALL-OK-v1" + a.slot.encode() + a.ticket.encode() + bytes.fromhex(a.digest)
    # No fallback connection if the operator's authenticated master is gone.
    ssh = ["ssh", "-F", "/dev/null", "-S", a.socket, "-oBatchMode=yes",
           "-oProxyCommand=false", "-oStrictHostKeyChecking=yes", "root@"+AP]
    run(*ssh[:-1], "-O", "check", ssh[-1])
    end = time.monotonic() + 180
    last = None
    count = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        while time.monotonic() < end:
            time.sleep(0.10)
            try:
                c = run(*ssh, "cat "+MAIL+"/challenge")
                if c == last:
                    continue
                last = c
                require(len(c) == 109 and c[:77] == expected)
                start = time.monotonic()
                web = pool.submit(luci)
                probes = [pool.submit(wireless, ip) for ip in a.probes]
                lines = run(*ssh, INFO).splitlines()
                peers = [p.result() for p in probes]
                sig = authorize(c, expected, lines, peers, web.result(), time.monotonic()-start, key)
                run(*ssh, "cd "+MAIL+" && umask 077 && cat > reply.new && mv reply.new reply",
                    data=sig)
                count += 1
            except (ValueError, KeyError, OSError, subprocess.SubprocessError):
                continue
    print(count, "receipts delivered; verify both environment copies independently")
    if not count:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
