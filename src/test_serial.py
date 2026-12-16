import os
import pty
import select
import termios
import unittest
import xr1710 as xr

banner = b"\x1b[32mU-Boot 2026.07-00760-gab7fd65100f1 (test)\x1b[0m\r\nU-Boot> "


class Serial(unittest.TestCase):
    def test_unknown(self):
        for data in (b"", b"U-Boot>", b"Press x", b"UBI", b"secret"):
            self.assertEqual(xr.classify(data), ["unknown"])

    def test_mixed(self):
        self.assertEqual(xr.classify(banner+b"\r\nU-Boot 2026.07-invalid\r\nU-Boot> "),
                         ["community-version", "secondary-prompt", "unknown-version"])

    def test_stages(self):
        self.assertEqual(xr.classify(b"U-Boot 2014.04-rc1 AXON\r\n"
                                     b"Machine model: Gemtek XR1710G\n"
                                     b"XR1710G R0 | RAM diagnostics\nKernel panic - not syncing"),
                         ["factory-version", "linux-board", "ram-diagnostic", "kernel-panic"])

    def test_lab_stages(self):
        self.assertEqual(xr.classify(b"U-Boot 2026.07-xr-ab-t5 (lab)\nU-Boot>\n"
                                     b"XR1710G R1 | RAM diagnostics\n"
                                     b"XR1710G M1 | RAM maintenance\n"),
                         ["trial-secondary", "ram-diagnostic", "ram-maintenance"])

    def test_receive_only(self):
        master, slave = pty.openpty()
        fd = os.open(os.ttyname(slave), os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            xr.tty.setraw(slave)
            saved = termios.tcgetattr(fd)
            os.write(master, banner[:8])
            os.write(master, banner[8:])
            self.assertEqual(xr.capture(fd, 0.2), ["community-version", "secondary-prompt"])
            self.assertEqual(termios.tcgetattr(fd), saved)
            self.assertFalse(select.select([master], [], [], 0)[0])
        finally:
            for f in (fd, slave, master):
                os.close(f)


if __name__ == "__main__":
    unittest.main()
