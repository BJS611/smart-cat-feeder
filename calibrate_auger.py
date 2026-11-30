#!/usr/bin/env python3
"""Interactive auger calibration logger for the DS04-NFC calibration sketch.

Requires arduino/auger_calibration_ds04nfc uploaded to the Uno.
NOT for the feeder sketch: it uses SPIN/RUNMS/US commands that only exist
in the calibration firmware.

Modes:
  --find-stop      step the pulse width and ask whether the auger moves,
                   to find the neutral (stop) pulse for SETSTOP.
  (default)        run N trials of SPIN or RUNMS, ask for the weighed grams
                   after each, append rows to a CSV and print g/rev and g/s.
"""
import argparse
import csv
import statistics
import time
from datetime import datetime
from pathlib import Path

from cat_servo_bridge import ArduinoBridge

BASE = Path(__file__).resolve().parent
DEFAULT_CSV = BASE / "results" / "auger_calibration.csv"
CSV_FIELDS = [
    "timestamp", "hopper_level", "stop_us", "run_us", "ms_per_rev",
    "command", "revs", "commanded_ms", "actual_ms", "grams",
]


def summarize(rows, ms_per_rev=None):
    """Return calibration statistics from trial rows.

    Each row needs 'grams' and 'actual_ms'; 'revs' is optional (0 for RUNMS).
    grams_per_rev is derived from ms_per_rev when the trial was time-based.
    """
    if not rows:
        raise ValueError("Belum ada data percobaan")
    grams = [float(r["grams"]) for r in rows]
    seconds = [float(r["actual_ms"]) / 1000.0 for r in rows]
    per_second = [g / s for g, s in zip(grams, seconds) if s > 0]
    result = {
        "trials": len(rows),
        "grams_mean": statistics.mean(grams),
        "grams_stdev": statistics.stdev(grams) if len(grams) > 1 else 0.0,
        "grams_per_second": statistics.mean(per_second) if per_second else None,
    }
    if ms_per_rev:
        per_rev = [g / (float(r["actual_ms"]) / ms_per_rev) for g, r in zip(grams, rows)
                   if float(r["actual_ms"]) > 0]
        result["grams_per_rev"] = statistics.mean(per_rev)
        result["grams_per_rev_stdev"] = statistics.stdev(per_rev) if len(per_rev) > 1 else 0.0
    mean = result["grams_mean"]
    result["cv_percent"] = (result["grams_stdev"] / mean * 100.0) if mean > 0 else None
    return result


def portion_ms(target_grams, grams_per_second):
    """Motor run time (ms) needed for a target portion."""
    if grams_per_second is None or grams_per_second <= 0:
        raise ValueError("grams_per_second harus > 0")
    return int(round(target_grams / grams_per_second * 1000.0))


def send_and_wait(bridge, command, prefixes, timeout):
    """Send one line and return the first reply starting with any prefix."""
    bridge.serial.reset_input_buffer()
    bridge._write(command + "\n")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = bridge.serial.readline().decode("ascii", errors="replace").strip()
        if not line:
            continue
        print("[ARDUINO]", line, flush=True)
        if line.startswith("ERR"):
            raise RuntimeError("Arduino menolak %r: %s" % (command, line))
        if line.startswith(prefixes):
            return line
    raise RuntimeError("Tidak ada balasan untuk %r dalam %.1f s" % (command, timeout))


def parse_kv(line):
    return dict(part.split("=", 1) for part in line.split() if "=" in part)


def apply_settings(bridge, args):
    if args.stop_us:
        send_and_wait(bridge, "SETSTOP %d" % args.stop_us, ("OK",), 2.0)
    if args.run_us:
        send_and_wait(bridge, "SETRUN %d" % args.run_us, ("OK",), 2.0)
    if args.ms_per_rev:
        send_and_wait(bridge, "SETMSREV %d" % args.ms_per_rev, ("OK",), 2.0)
    status = parse_kv(send_and_wait(bridge, "STATUS", ("STATUS",), 2.0))
    if "stop_us" not in status:
        raise RuntimeError("Firmware kalibrasi tidak terdeteksi. Upload auger_calibration_ds04nfc.")
    return status


def find_stop(bridge, start, end, step):
    still = []
    print("[STOP] Amati auger. Jawab y jika BERGERAK, n jika DIAM. Ctrl+C untuk berhenti.")
    try:
        for us in range(start, end + 1, step):
            send_and_wait(bridge, "US %d" % us, ("HOLD",), 2.0)
            time.sleep(0.3)
            answer = input("  %d us bergerak? [y/n] " % us).strip().lower()
            if answer.startswith("n"):
                still.append(us)
    finally:
        send_and_wait(bridge, "STOP", ("STOPPED", "RUN_DONE"), 2.0)
    if not still:
        print("[STOP] Tidak ada nilai yang diam. Perlebar rentang atau setel trim servo.")
        return None
    neutral = (min(still) + max(still)) // 2
    print("[STOP] Diam dari %d sampai %d us. Saran: SETSTOP %d (--stop-us %d)"
          % (min(still), max(still), neutral, neutral))
    return neutral


def run_trials(bridge, args, status):
    ms_per_rev = int(status.get("ms_per_rev", "0") or 0)
    if args.revs and ms_per_rev == 0:
        raise RuntimeError("SPIN butuh --ms-per-rev (ukur dulu waktu 10 putaran / 10).")
    if args.revs:
        command, commanded_ms = "SPIN %d" % args.revs, args.revs * ms_per_rev
    else:
        command, commanded_ms = "RUNMS %d" % args.ms, args.ms

    args.csv.parent.mkdir(parents=True, exist_ok=True)
    new_file = not args.csv.exists()
    rows = []
    with args.csv.open("a", newline="") as fh:
        writer = csv.DictWriter(fh, fieldnames=CSV_FIELDS)
        if new_file:
            writer.writeheader()
        for i in range(1, args.trials + 1):
            input("\n[%d/%d] Kosongkan wadah, TARA timbangan, lalu Enter untuk %s..."
                  % (i, args.trials, command))
            send_and_wait(bridge, command, ("RUN_START",), 2.0)
            done = _wait_done(bridge, commanded_ms / 1000.0 + 5.0)
            actual_ms = int(parse_kv(done).get("ms", commanded_ms))
            time.sleep(args.settle)
            while True:
                text = input("  Berat (gram): ").strip().replace(",", ".")
                try:
                    grams = float(text)
                    break
                except ValueError:
                    print("  Masukkan angka, contoh 4.3")
            row = {
                "timestamp": datetime.now().isoformat(timespec="seconds"),
                "hopper_level": args.hopper_level,
                "stop_us": status.get("stop_us"),
                "run_us": status.get("run_us"),
                "ms_per_rev": ms_per_rev,
                "command": command,
                "revs": args.revs or 0,
                "commanded_ms": commanded_ms,
                "actual_ms": actual_ms,
                "grams": grams,
            }
            writer.writerow(row)
            fh.flush()
            rows.append(row)
    return rows, ms_per_rev


def _wait_done(bridge, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        line = bridge.serial.readline().decode("ascii", errors="replace").strip()
        if not line:
            continue
        print("[ARDUINO]", line, flush=True)
        if line.startswith("RUN_DONE"):
            return line
    raise RuntimeError("RUN_DONE tidak diterima; tekan tombol D2 untuk STOP dan cek kabel.")


def print_summary(rows, ms_per_rev, target):
    s = summarize(rows, ms_per_rev or None)
    print("\n=== Ringkasan (%d percobaan) ===" % s["trials"])
    print("Berat rata-rata : %.2f g (simpangan baku %.2f g, CV %.1f%%)"
          % (s["grams_mean"], s["grams_stdev"], s["cv_percent"] or 0.0))
    print("Gram per detik  : %.3f g/s" % s["grams_per_second"])
    if "grams_per_rev" in s:
        print("Gram per putaran: %.2f g/rev (simpangan baku %.2f)"
              % (s["grams_per_rev"], s["grams_per_rev_stdev"]))
    if target:
        print("Porsi %.1f g    : jalankan motor %d ms" % (target, portion_ms(target, s["grams_per_second"])))
    if s["cv_percent"] and s["cv_percent"] > 15:
        print("[PERINGATAN] Variasi >15%: pakai lebih banyak putaran per porsi atau cek priming/hopper.")


def main():
    p = argparse.ArgumentParser(description="Kalibrasi auger DS04-NFC (gram per putaran / per detik)")
    p.add_argument("--port", default="/dev/ttyACM0")
    p.add_argument("--find-stop", action="store_true", help="Cari pulsa titik diam servo")
    p.add_argument("--from-us", type=int, default=1450)
    p.add_argument("--to-us", type=int, default=1550)
    p.add_argument("--step-us", type=int, default=5)
    p.add_argument("--stop-us", type=int, help="Kirim SETSTOP sebelum mulai")
    p.add_argument("--run-us", type=int, help="Kirim SETRUN (kecepatan & arah) sebelum mulai")
    p.add_argument("--ms-per-rev", type=int, help="Kirim SETMSREV (hasil ukur 10 putaran / 10)")
    run = p.add_mutually_exclusive_group()
    run.add_argument("--revs", type=int, help="Tiap percobaan: SPIN <revs>")
    run.add_argument("--ms", type=int, default=3000, help="Tiap percobaan: RUNMS <ms> (default 3000)")
    p.add_argument("--trials", type=int, default=10)
    p.add_argument("--hopper-level", default="penuh", help="Label level hopper untuk CSV")
    p.add_argument("--settle", type=float, default=1.5, help="Detik tunggu sebelum menimbang")
    p.add_argument("--target-grams", type=float, help="Hitung waktu motor untuk porsi ini")
    p.add_argument("--csv", type=Path, default=DEFAULT_CSV)
    args = p.parse_args()

    bridge = ArduinoBridge(args.port)
    try:
        status = apply_settings(bridge, args)
        if args.find_stop:
            find_stop(bridge, args.from_us, args.to_us, args.step_us)
            return
        rows, ms_per_rev = run_trials(bridge, args, status)
        print_summary(rows, ms_per_rev, args.target_grams)
        print("Data disimpan di %s" % args.csv)
    except KeyboardInterrupt:
        print("\n[STOP] Dihentikan pengguna.")
    finally:
        try:
            bridge._write("STOP\n")
        except Exception:
            pass
        bridge.close()


if __name__ == "__main__":
    main()
