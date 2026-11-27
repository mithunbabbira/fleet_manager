#!/usr/bin/env python3
"""Desk / field smoke validation for firmware_v2 master over USB console.

Detects the ESP32-C6 USB-Serial/JTAG port, runs CLI checks, and prints a
pass/fail summary. Exit 0 only when required checks pass.

Examples:
  python3 tools/validate_device.py
  python3 tools/validate_device.py --port /dev/cu.usbmodem1101
  python3 tools/validate_device.py --require-gps --require-obd
"""

from __future__ import annotations

import argparse
import glob
import re
import sys
import time
from dataclasses import dataclass, field

try:
    import serial
except ImportError:
    print("pyserial required: pip install pyserial", file=sys.stderr)
    sys.exit(2)


ANSI_RE = re.compile(r"\x1b\[[0-9;]*m")


def strip_ansi(s: str) -> str:
    return ANSI_RE.sub("", s)


def find_ports() -> list[str]:
    patterns = (
        "/dev/cu.usbmodem*",
        "/dev/cu.usbserial*",
        "/dev/tty.usbmodem*",
        "/dev/tty.usbserial*",
        "/dev/ttyACM*",
        "/dev/ttyUSB*",
    )
    found: list[str] = []
    for pat in patterns:
        found.extend(sorted(glob.glob(pat)))
    # Prefer cu.* on macOS
    cu = [p for p in found if "/cu." in p]
    return cu or found


@dataclass
class CheckResult:
    name: str
    ok: bool
    detail: str = ""
    required: bool = True


@dataclass
class Report:
    checks: list[CheckResult] = field(default_factory=list)

    def add(self, name: str, ok: bool, detail: str = "", required: bool = True) -> None:
        self.checks.append(CheckResult(name, ok, detail, required))

    @property
    def failed_required(self) -> list[CheckResult]:
        return [c for c in self.checks if c.required and not c.ok]

    @property
    def passed(self) -> bool:
        return not self.failed_required


class DeviceConsole:
    def __init__(self, port: str, baud: int = 115200) -> None:
        self.port = port
        self.ser = serial.Serial(port, baud, timeout=0.2)

    def close(self) -> None:
        self.ser.close()

    def drain(self, seconds: float = 0.2) -> str:
        end = time.time() + seconds
        buf = ""
        while time.time() < end:
            n = self.ser.in_waiting
            if n:
                buf += self.ser.read(n).decode("utf-8", "replace")
            else:
                time.sleep(0.05)
        return strip_ansi(buf)

    def cmd(
        self,
        line: str,
        timeout: float = 20.0,
        quiet_after: float = 1.5,
        until: str | None = None,
    ) -> str:
        """Send a CLI line and collect serial until timeout, quiet gap, or `until` regex.

        LTE HTTP commands often go silent for several seconds after the first log
        line; pass `until` (e.g. r'uplink test:') so we do not cut off early.
        """
        if self.ser.in_waiting:
            self.ser.read(self.ser.in_waiting)
        self.ser.write((line + "\r\n").encode())
        self.ser.flush()
        buf = ""
        quiet = None
        t0 = time.time()
        until_re = re.compile(until) if until else None
        while time.time() - t0 < timeout:
            n = self.ser.in_waiting
            if n:
                buf += self.ser.read(n).decode("utf-8", "replace")
                quiet = time.time()
                if until_re and until_re.search(strip_ansi(buf)):
                    # brief drain for trailing status on same tick
                    time.sleep(0.3)
                    if self.ser.in_waiting:
                        buf += self.ser.read(self.ser.in_waiting).decode("utf-8", "replace")
                    break
            elif buf and quiet and time.time() - quiet > quiet_after and not until_re:
                break
            else:
                time.sleep(0.05)
        return strip_ansi(buf)


def parse_status(text: str) -> dict[str, str]:
    out: dict[str, str] = {}
    m = re.search(r"fw=(\S+)", text)
    if m:
        out["fw"] = m.group(1)
    m = re.search(r"device_id=(\S+)", text)
    if m:
        out["device_id"] = m.group(1)
    m = re.search(r"lte: uart=(\w+) sim=(\w+) reg=(\w+) att=(\w+) csq=(\d+)", text)
    if m:
        out["lte_uart"], out["lte_sim"], out["lte_reg"], out["lte_att"], out["lte_csq"] = m.groups()
    m = re.search(r"gps: ok=(\w+) lat=([0-9.-]+) lng=([0-9.-]+)", text)
    if m:
        out["gps_ok"], out["gps_lat"], out["gps_lng"] = m.groups()
    m = re.search(r"can: mcp=(\w+) ready=(\w+) protocol=(\S+)", text)
    if m:
        out["mcp"], out["can_ready"], out["can_protocol"] = m.groups()
    m = re.search(r"obd: en=(\w+) fresh=(\w+) rpm=(\S+) speed=(\S+)", text)
    if m:
        out["obd_en"], out["obd_fresh"], out["obd_rpm"], out["obd_speed"] = m.groups()
    m = re.search(r"uplink: en=(\w+) node=(\S+) http=(\d+) ok=(\d+) fail=(\d+)", text)
    if m:
        out["uplink_en"], out["node_id"], out["http"], out["ok"], out["fail"] = m.groups()
    m = re.search(r'url=(https://\S+)', text)
    if m:
        out["uplink_url"] = m.group(1)
    return out


def wait_lte(dev: DeviceConsole, seconds: float = 60.0) -> str:
    """Poll status until LTE registered or timeout."""
    deadline = time.time() + seconds
    last = ""
    while time.time() < deadline:
        last = dev.cmd("status", timeout=12.0)
        st = parse_status(last)
        if st.get("lte_sim") == "yes" and st.get("lte_reg") == "yes":
            return last
        time.sleep(3.0)
    return last


def run_validation(
    port: str,
    *,
    require_gps: bool,
    require_obd: bool,
    require_sd: bool,
    skip_uplink: bool,
    settle_s: float,
) -> Report:
    report = Report()
    dev = DeviceConsole(port)
    try:
        print(f"port={port}")
        print(f"settling {settle_s:.0f}s…")
        boot = dev.drain(settle_s)
        if boot.strip():
            # Keep quiet unless useful
            pass

        status = wait_lte(dev, seconds=90.0)
        st = parse_status(status)
        print("\n=== STATUS ===")
        print(status.strip() or "(empty)")

        fw = st.get("fw", "")
        report.add("firmware", bool(fw), fw or "missing fw=")
        did = st.get("device_id", "")
        report.add("device_id", bool(did) and did not in ("(empty)",), did or "empty")

        report.add(
            "lte_uart",
            st.get("lte_uart") == "yes",
            f"uart={st.get('lte_uart', '?')}",
        )
        report.add(
            "lte_sim",
            st.get("lte_sim") == "yes",
            f"sim={st.get('lte_sim', '?')}",
        )
        report.add(
            "lte_reg",
            st.get("lte_reg") == "yes",
            f"reg={st.get('lte_reg', '?')} att={st.get('lte_att', '?')} csq={st.get('lte_csq', '?')}",
        )
        report.add(
            "lte_att",
            st.get("lte_att") == "yes",
            f"att={st.get('lte_att', '?')}",
        )

        print("\n=== SD ===")
        sd = dev.cmd("sd", timeout=8.0)
        print(sd.strip() or "(empty)")
        sd_ok = "mounted=yes" in sd
        report.add("sd", sd_ok, "mounted" if sd_ok else "mount fail", required=require_sd)

        print("\n=== CAN ===")
        can = dev.cmd("can", timeout=10.0)
        print(can.strip() or "(empty)")
        mcp_ok = st.get("mcp") == "yes" or "mcp=yes" in can
        report.add("mcp2515", mcp_ok, st.get("mcp", "mcp from can CLI"))

        print("\n=== GPS ===")
        gps = dev.cmd("gps", timeout=10.0)
        print(gps.strip() or "(empty)")
        gps_ok = st.get("gps_ok") == "yes" or "gps: ok=yes" in gps
        detail = ""
        if gps_ok:
            detail = f"lat={st.get('gps_lat', '?')} lng={st.get('gps_lng', '?')}"
        report.add("gps", gps_ok, detail or "no fix", required=require_gps)

        obd_ok = st.get("can_ready") == "yes" or st.get("obd_fresh") == "yes"
        report.add(
            "obd",
            obd_ok,
            f"ready={st.get('can_ready', '?')} fresh={st.get('obd_fresh', '?')} "
            f"rpm={st.get('obd_rpm', '?')} speed={st.get('obd_speed', '?')}",
            required=require_obd,
        )

        print("\n=== UPLINK STATUS ===")
        ul = dev.cmd("uplink status", timeout=10.0)
        print(ul.strip() or "(empty)")
        ust = parse_status(status + "\n" + ul)
        if ust.get("uplink_url"):
            print(f"(url={ust['uplink_url']})")

        if skip_uplink:
            report.add("uplink_test", True, "skipped", required=False)
        else:
            print("\n=== UPLINK ONCE ===")
            once = dev.cmd(
                "uplink once",
                timeout=70.0,
                until=r"uplink once:\s*\S+",
            )
            print(once.strip() or "(empty)")
            # once may legitimately be NOT_FOUND without GPS/OBD
            once_ok = "ESP_OK" in once or "http=200" in once.lower() or "ok http=200" in once
            report.add(
                "uplink_once",
                once_ok or "ESP_ERR_NOT_FOUND" in once,
                "ESP_OK" if once_ok else ("no events (ok if no GPS/OBD)" if "NOT_FOUND" in once else "fail"),
                required=False,
            )

            print("\n=== UPLINK TEST ===")
            test = dev.cmd(
                "uplink test",
                timeout=80.0,
                until=r"uplink test:\s*\S+",
            )
            print(test.strip() or "(empty)")
            test_ok = "uplink test: ESP_OK" in test or ("lab/1089 ok http=200" in test)
            if test_ok:
                detail = "HTTP 200"
            else:
                m_fail = re.search(r"uplink test:\s*(\S+)", test)
                detail = m_fail.group(1) if m_fail else "no result line (timeout?)"
            report.add("uplink_test", test_ok, detail)

        print("\n=== STATUS FINAL ===")
        final = dev.cmd("status", timeout=15.0)
        print(final.strip() or "(empty)")
    finally:
        dev.close()
    return report


def print_summary(report: Report) -> None:
    print("\n========== SUMMARY ==========")
    width = max(len(c.name) for c in report.checks) if report.checks else 8
    for c in report.checks:
        flag = "PASS" if c.ok else ("FAIL" if c.required else "WARN")
        req = "required" if c.required else "optional"
        print(f"  [{flag}] {c.name:<{width}}  ({req})  {c.detail}")
    print("=============================")
    if report.passed:
        print("RESULT: PASS")
    else:
        failed = ", ".join(c.name for c in report.failed_required)
        print(f"RESULT: FAIL ({failed})")


def main() -> int:
    ap = argparse.ArgumentParser(description="Validate fleet_v2_master on a connected board")
    ap.add_argument("--port", help="Serial port (default: auto-detect)")
    ap.add_argument("--settle", type=float, default=12.0, help="Seconds to wait after open")
    ap.add_argument("--require-gps", action="store_true", help="Fail if no GPS fix")
    ap.add_argument("--require-obd", action="store_true", help="Fail if OBD not linked")
    ap.add_argument("--require-sd", action="store_true", help="Fail if SD not mounted")
    ap.add_argument("--skip-uplink", action="store_true", help="Skip uplink once/test")
    args = ap.parse_args()

    ports = find_ports()
    if args.port:
        port = args.port
    elif ports:
        port = ports[0]
        if len(ports) > 1:
            print(f"note: multiple ports {ports}; using {port}", file=sys.stderr)
    else:
        print("No USB serial port found (cu.usbmodem* / ttyACM*)", file=sys.stderr)
        return 2

    report = run_validation(
        port,
        require_gps=args.require_gps,
        require_obd=args.require_obd,
        require_sd=args.require_sd,
        skip_uplink=args.skip_uplink,
        settle_s=args.settle,
    )
    print_summary(report)
    return 0 if report.passed else 1


if __name__ == "__main__":
    sys.exit(main())
