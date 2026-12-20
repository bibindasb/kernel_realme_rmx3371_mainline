#!/usr/bin/env python3
"""Offline classification tests for sdx55-modem-health."""

import json
import subprocess
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "sdx55-modem-health"


def create_base_sysfs(root: Path, with_channels: bool = True,
                      recovery_state: str | None = None) -> None:
    pci = root / "bus/pci/devices/0002:01:00.0"
    (pci / "power").mkdir(parents=True, exist_ok=True)
    (pci / "vendor").write_text("0x17cb\n")
    (pci / "device").write_text("0x0306\n")
    (pci / "power/control").write_text("on\n")
    (pci / "power/runtime_status").write_text("active\n")
    if recovery_state is not None:
        (pci / "mhi_recovery_state").write_text(recovery_state + "\n")

    rp = root / "bus/pci/devices/0002:00:00.0"
    rp.mkdir(parents=True, exist_ok=True)
    (rp / "current_link_speed").write_text("8.0 GT/s PCIe\n")
    (rp / "current_link_width").write_text("2\n")

    (root / "bus/mhi/devices/mhi0").mkdir(parents=True, exist_ok=True)
    if with_channels:
        (root / "bus/mhi/devices/mhi0_IPCR").mkdir(parents=True, exist_ok=True)
        (root / "bus/mhi/devices/mhi0_IP_HW0").mkdir(parents=True, exist_ok=True)
        (root / "class/net/mhi_hwip0").mkdir(parents=True, exist_ok=True)


def run_check(sysfs: Path, dmesg: Path, mm_list: Path, mm_modem: Path | None,
              uptime_s: float = 52000.0, run_dir: Path | None = None) -> tuple[int, dict]:
    cmd = [
        "python3",
        str(SCRIPT),
        "--json",
        "--sysfs-root", str(sysfs),
        "--dmesg-file", str(dmesg),
        "--mmcli-list-json", str(mm_list),
        "--uptime-seconds", str(uptime_s),
    ]
    if mm_modem is not None:
        cmd.extend(["--mmcli-modem-json", str(mm_modem)])
    if run_dir is not None:
        cmd.extend(["--write-state", "--run-dir", str(run_dir)])
    res = subprocess.run(cmd, capture_output=True, text=True, check=False)
    return res.returncode, json.loads(res.stdout)


class Sdx55ModemHealthTests(unittest.TestCase):
    def test_modem_dead_from_kernel_incident_and_no_mm_modem(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td)
            sysfs = p / "sys"
            run_dir = p / "run"
            create_base_sysfs(sysfs, with_channels=False)
            dmesg = p / "dmesg.log"
            dmesg.write_text(
                "mhi mhi0: Received EE event: MISSION MODE\n"
                "mhi-pci-generic 0002:01:00.0: Device died\n"
                "pcieport 0002:00:00.0: Data Link Layer Link Active not set in 100 msec\n"
                "mhi-pci-generic 0002:01:00.0: Recovery failed: -25\n"
            )
            mm_list = p / "mm_list.json"
            mm_list.write_text(json.dumps({"modem-list": []}))

            rc, data = run_check(sysfs, dmesg, mm_list, None, run_dir=run_dir)
            self.assertEqual(rc, 2)
            self.assertEqual(data["state"], "MODEM_DEAD")
            self.assertIn("NOT a missing SIM", data["summary"])
            self.assertTrue((run_dir / "sdx55-modem-dead").exists())
            self.assertIn("STATE=MODEM_DEAD", (run_dir / "sdx55-modem-health.state").read_text())

    def test_modem_dead_from_sysfs_recovery_state(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td)
            sysfs = p / "sys"
            create_base_sysfs(sysfs, with_channels=False, recovery_state="failed:-25")
            dmesg = p / "dmesg.log"
            dmesg.write_text("")
            mm_list = p / "mm_list.json"
            mm_list.write_text(json.dumps({"modem-list": []}))

            rc, data = run_check(sysfs, dmesg, mm_list, None)
            self.assertEqual(rc, 2)
            self.assertEqual(data["state"], "MODEM_DEAD")
            self.assertIn("failed:-25", data["summary"])

    def test_sim_missing_when_modem_alive_in_mm(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td)
            sysfs = p / "sys"
            run_dir = p / "run"
            create_base_sysfs(sysfs, with_channels=True, recovery_state="ok")
            dmesg = p / "dmesg.log"
            dmesg.write_text("mhi mhi0: Received EE event: MISSION MODE\n")
            mm_list = p / "mm_list.json"
            mm_list.write_text(json.dumps({"modem-list": ["/org/freedesktop/ModemManager1/Modem/0"]}))
            mm_modem = p / "mm_modem.json"
            mm_modem.write_text(json.dumps({
                "modem": {
                    "generic": {
                        "state": "failed",
                        "state-failed-reason": "sim-missing",
                        "power-state": "on",
                        "sim": "--",
                    }
                }
            }))

            rc, data = run_check(sysfs, dmesg, mm_list, mm_modem, run_dir=run_dir)
            self.assertEqual(rc, 3)
            self.assertEqual(data["state"], "SIM_MISSING")
            self.assertIn("SIM card is missing", data["summary"])
            self.assertFalse((run_dir / "sdx55-modem-dead").exists())

    def test_modem_healthy_clears_dead_marker(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td)
            sysfs = p / "sys"
            run_dir = p / "run"
            run_dir.mkdir(parents=True)
            (run_dir / "sdx55-modem-dead").write_text("stale\n")
            create_base_sysfs(sysfs, with_channels=True, recovery_state="ok")
            dmesg = p / "dmesg.log"
            dmesg.write_text("mhi mhi0: Received EE event: MISSION MODE\n")
            mm_list = p / "mm_list.json"
            mm_list.write_text(json.dumps({"modem-list": ["/org/freedesktop/ModemManager1/Modem/0"]}))
            mm_modem = p / "mm_modem.json"
            mm_modem.write_text(json.dumps({
                "modem": {
                    "generic": {
                        "state": "connected",
                        "state-failed-reason": "--",
                        "power-state": "on",
                        "sim": "/org/freedesktop/ModemManager1/SIM/1",
                    }
                }
            }))

            rc, data = run_check(sysfs, dmesg, mm_list, mm_modem, run_dir=run_dir)
            self.assertEqual(rc, 0)
            self.assertEqual(data["state"], "MODEM_HEALTHY")
            self.assertFalse((run_dir / "sdx55-modem-dead").exists())


if __name__ == "__main__":
    unittest.main()
