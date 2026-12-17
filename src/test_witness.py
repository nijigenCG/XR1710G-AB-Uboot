import base64
import json
import subprocess
from pathlib import Path
from cryptography.hazmat.primitives import serialization
import unittest
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from witness import authorize


class Evidence(unittest.TestCase):
    def test_binding(self):
        key = Ed25519PrivateKey.generate()
        target = b"XR-ALL-OK-v1b" + b"1"*32 + b"d"*32
        data = target + b"x"*32
        peers = ["a", "b", "c"]
        lines = []
        for mac, freq in zip(peers, (2412, 5240, 6135)):
            lines.extend(base64.b64encode(json.dumps(obj).encode()) for obj in
                         (dict(freq=freq, status="ENABLED"),
                          dict(freq=freq, clients={mac: dict(auth=True, assoc=True, authorized=True)})))
        args = [data, target, lines, peers, True, 0.1, key]
        key.public_key().verify(authorize(*args), data)
        if Path("check-receipt").is_file():
            key = serialization.load_pem_private_key(Path("health.key").read_bytes(), None)
            subprocess.run(["./check-receipt"], input=data+authorize(*args[:-1],key), check=True)
        for i, bad in ((0, data[:-1]), (1, b"0"*77), (2, lines[:4]),
                       (2, lines[2:]+lines[:2]), (3, peers[::-1]), (3, ["a"]*3),
                       (4, False), (5, 0.86)):
            changed = args.copy()
            changed[i] = bad
            with self.assertRaises((ValueError, KeyError)):
                authorize(*changed)


if __name__ == "__main__":
    unittest.main()
