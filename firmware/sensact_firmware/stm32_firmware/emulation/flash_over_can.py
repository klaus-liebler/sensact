#!/usr/bin/env python3
"""Ein Paket ueber CAN in den Emulator flashen: der Sende-Automat des ESP32-Gateways
(boot/boot_sender.hpp, als host_test-Programm sender_pipe) gegen den echten Bootloader und die
Firmware in Renode (bxCAN-Modell, Flash), verbunden ueber den canInjector am CAN-Hub.

  python -I emulation/flash_over_can.py build/lvng/sensact_f103.elf \\
      --bootloader build/bootloader/sensact_f103_boot.elf --package build/lvng/sensact_f103.bin \\
      --sender build/host_test/sender_pipe.exe --force

Ablauf: Renode starten (Firmware hinter dem Bootloader), warten bis die Firmware laeuft ("sealed"),
dann sender_pipe starten: dessen "TX"-Zeilen gehen als "sysbus.canInjector Send" an den Monitor, was
der Injector empfaengt ("sysbus.canInjector Take", alle 20 ms) geht zurueck an sender_pipe. Erfolg
(Exit-Code 0): sender_pipe meldet DONE, und die Firmware startet danach ein zweites Mal ("sealed").
Ohne --force hat die Station das Paket schon: dann nur START.
"""
from __future__ import annotations

import argparse
import queue
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from run import free_port  # noqa: E402

FRAME = re.compile(r"0x([0-9A-Fa-f]{8}): ([0-9A-Fa-f]*)")


def reader(stream, out: queue.Queue, decode=True):
    for raw in iter(stream.readline, b"" if not decode else ""):
        out.put(raw)
    out.put(None)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("elf", type=Path, help="ELF der Firmware (versiegelt)")
    ap.add_argument("--bootloader", type=Path, required=True)
    ap.add_argument("--package", type=Path, required=True, help="das .bin, das uebertragen wird")
    ap.add_argument("--sender", type=Path, required=True, help="host_test-Programm sender_pipe")
    ap.add_argument("--station", type=int)
    ap.add_argument("--force", action="store_true")
    ap.add_argument("--platform", choices=["sensactup02", "sensacths08"], default="sensactup02")
    ap.add_argument("--seconds", type=float, default=300.0)
    ap.add_argument("--renode", type=Path, default=Path("C:/opt/renode/renode.exe"))
    ap.add_argument("--renode-log", type=Path)
    ap.add_argument("--verbose", action="store_true", help="Antworten des Monitors ausgeben (ausser Take)")
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    import socket
    port, monitor_port = free_port(), free_port()
    commands = "; ".join([
        f"$bin=@{args.elf.resolve().as_posix()}",
        f"$boot=@{args.bootloader.resolve().as_posix()}",
        f"include @{(HERE / (args.platform + '_boot.resc')).as_posix()}",
        f'emulation CreateServerSocketTerminal {port} "console" false',
        "connector Connect sysbus.usart1 console",
        "sysbus.gpioPortA OnGPIO 2 true",
        "start",
    ])
    log = open(args.renode_log, "wb") if args.renode_log else subprocess.DEVNULL
    proc = subprocess.Popen([str(args.renode), "--disable-gui", "--plain", "--port", str(monitor_port), "-e", commands],
                            stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    sender = None
    try:
        deadline = time.monotonic() + 60
        while True:
            try:
                console = socket.create_connection(("127.0.0.1", port), timeout=1)
                break
            except OSError:
                if proc.poll() is not None or time.monotonic() > deadline:
                    print("Renode hat die Konsole nicht geoeffnet", file=sys.stderr)
                    return 2
                time.sleep(0.2)
        monitor = socket.create_connection(("127.0.0.1", monitor_port), timeout=5)
        console.settimeout(0.01)
        monitor.settimeout(0.01)
        text = ""
        monitor_text = ""
        start = time.monotonic()
        end = start + args.seconds
        sender_out: queue.Queue = queue.Queue()
        result = None
        sealed_before = 0
        sealed_at = None
        last_take = 0.0
        tx = 0
        state_line = ""

        def console_poll():
            nonlocal text
            try:
                chunk = console.recv(4096)
            except socket.timeout:
                return
            s = chunk.decode("utf-8", errors="replace").replace("\r", "")
            sys.stdout.write(s)
            sys.stdout.flush()
            text += s

        while time.monotonic() < end:
            console_poll()
            if sender is None and sealed_at is None and "sealed" in text:
                sealed_at = time.monotonic()
            # erst starten, wenn alles bisher Empfangene (das HELLO vom Einschalten) weggeworfen ist
            if sender is None and sealed_at is not None and time.monotonic() - sealed_at >= 0.5:
                sealed_before = text.count("sealed")
                cmd = [str(args.sender), str(args.package)]
                if args.station is not None:
                    cmd += ["--station", str(args.station)]
                if args.force:
                    cmd.append("--force")
                print(f"\n[flash] {' '.join(cmd)}", flush=True)
                sender = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
                threading.Thread(target=reader, args=(sender.stdout, sender_out), daemon=True).start()
            # sender_pipe -> Monitor
            batch = []
            while True:
                try:
                    line = sender_out.get_nowait()
                except queue.Empty:
                    break
                if line is None:
                    break
                line = line.strip()
                if line.startswith("TX "):
                    _, fid, *data = line.split(" ")
                    # ohne Nutzdaten: eigene Ueberladung, der Monitor nimmt "" nicht als Argument
                    batch.append(f'sysbus.canInjector Send 0x{fid} "{data[0]}"' if data and data[0]
                                 else f"sysbus.canInjector Send 0x{fid}")
                    tx += 1
                elif line.startswith("STATE "):
                    state_line = line
                    print(f"[flash] {line}", flush=True)
                elif line.startswith("RESULT "):
                    result = line
                    print(f"[flash] {line}", flush=True)
            if batch:
                monitor.sendall(("\n".join(batch) + "\n").encode())
            # Monitor -> sender_pipe
            now = time.monotonic()
            if now - last_take >= 0.02:
                last_take = now
                monitor.sendall(b"sysbus.canInjector Take\n")
            try:
                monitor_text += monitor.recv(65536).decode(errors="replace").replace("\r", "")
            except socket.timeout:
                pass
            *lines, monitor_text = monitor_text.split("\n")
            for line in lines:
                if args.verbose and line.strip() and "Take" not in line and not FRAME.search(line):
                    print(f"[monitor] {line.strip()}", flush=True)
                for m in FRAME.finditer(line):
                    if sender is not None and sender.poll() is None:
                        sender.stdin.write(f"{m.group(1)} {m.group(2)}\n")
                        sender.stdin.flush()
            if result is not None:
                # nach DONE: die Firmware muss erneut starten
                if not result.startswith("RESULT DONE"):
                    break
                if text.count("sealed") > sealed_before:
                    print(f"\n=> uebertragen und gestartet in {now - start:.1f} s, {tx} Frames gesendet", flush=True)
                    return 0
        print(f"\n=> nicht fertig: {result or state_line or 'kein Sender'}", file=sys.stderr)
        return 1
    finally:
        if sender is not None and sender.poll() is None:
            sender.kill()
        proc.kill()


if __name__ == "__main__":
    sys.exit(main())
