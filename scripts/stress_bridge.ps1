#Requires -Version 5.1
<#
.SYNOPSIS
  Stress ESP32 + BW16 netbridge: serial watch + MQTT RPC flood.

.DESCRIPTION
  Opens COM (ESP log), counts READY xfer lines / TWDT / panic / Guru.
  Optionally floods platform RPC (rpc-list) via cursor MCP is left to the agent;
  this script does UART ping flood + serial analysis.

.PARAMETER Port
  ESP UART (default COM7).

.PARAMETER Seconds
  Duration (default 60).

.PARAMETER UartFlood
  Send !PING every IntervalMs on UART (loads console + keeps link busy).

.PARAMETER IntervalMs
  UART flood interval (default 200).

.EXAMPLE
  .\scripts\stress_bridge.ps1 -Seconds 90
  .\scripts\stress_bridge.ps1 -Seconds 120 -UartFlood
#>
param(
    [string]$Port = "COM7",
    [int]$Seconds = 60,
    [switch]$UartFlood,
    [int]$IntervalMs = 200
)

$ErrorActionPreference = "Stop"
$Py = if (Test-Path "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe") {
    "$env:USERPROFILE\.espressif\python_env\idf5.5_py3.13_env\Scripts\python.exe"
} else { "python" }

$script = Join-Path $env:TEMP "embed_stress_bridge.py"
@'
import serial, time, sys, re, threading

port = sys.argv[1]
secs = int(sys.argv[2])
flood = sys.argv[3] == "1"
interval = float(sys.argv[4]) / 1000.0

s = serial.Serial()
s.port = port
s.baudrate = 115200
s.timeout = 0.2
s.dtr = False
s.rts = False
s.open()
s.dtr = False
s.rts = False

stats = {
    "bytes": 0,
    "ready": 0,
    "xfer": [],
    "twdt": 0,
    "panic": 0,
    "guru": 0,
    "mismatch": 0,
    "mqtt_up": 0,
    "wifi_down": 0,
    "pings_sent": 0,
    "boot": 0,
}
lock = threading.Lock()
stop = threading.Event()

xfer_re = re.compile(
    r"READY gpio(\d+) want=(\d+) pin=(\d+)( MISMATCH)? xfer=(\d+)/5s \(hi=(\d+)\) txq=(\d+) rxq=(\d+)"
)

def reader():
    buf = b""
    while not stop.is_set():
        chunk = s.read(4096)
        if not chunk:
            continue
        with lock:
            stats["bytes"] += len(chunk)
        buf += chunk
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            try:
                text = line.decode("utf-8", errors="replace")
            except Exception:
                continue
            with lock:
                if "xfer=" in text and "READY gpio" in text:
                    stats["ready"] += 1
                    m = xfer_re.search(text)
                    if m:
                        stats["xfer"].append({
                            "gpio": int(m.group(1)),
                            "want": int(m.group(2)),
                            "pin": int(m.group(3)),
                            "mismatch": bool(m.group(4)),
                            "xfer": int(m.group(5)),
                            "hi": int(m.group(6)),
                            "txq": int(m.group(7)),
                            "rxq": int(m.group(8)),
                        })
                        if m.group(4):
                            stats["mismatch"] += 1
                    print(text, flush=True)
                if "task_wdt" in text:
                    stats["twdt"] += 1
                    print("FAIL:", text, flush=True)
                if "Guru Meditation" in text or "panic'ed" in text:
                    stats["panic"] += 1
                    print("FAIL:", text, flush=True)
                if "Guru Meditation" in text:
                    stats["guru"] += 1
                if "mqtt up" in text:
                    stats["mqtt_up"] += 1
                if "wifi down" in text:
                    stats["wifi_down"] += 1
                if "rst:0x" in text or "POWERON" in text:
                    stats["boot"] += 1

def flooder():
    while not stop.is_set():
        try:
            s.write(b"!PING\n")
            with lock:
                stats["pings_sent"] += 1
        except Exception as e:
            print("uart write fail:", e, flush=True)
            break
        stop.wait(interval)

t = threading.Thread(target=reader, daemon=True)
t.start()
f = None
if flood:
    f = threading.Thread(target=flooder, daemon=True)
    f.start()

print(f"stress start port={port} secs={secs} uart_flood={flood}", flush=True)
time.sleep(secs)
stop.set()
time.sleep(0.5)
s.close()

with lock:
    xf = stats["xfer"]
    xfer_vals = [x["xfer"] for x in xf]
    rxq_vals = [x["rxq"] for x in xf]
    print("--- summary ---", flush=True)
    print(f"bytes={stats['bytes']} ready_lines={stats['ready']} pings={stats['pings_sent']}", flush=True)
    print(f"twdt={stats['twdt']} panic={stats['panic']} guru={stats['guru']} mismatch={stats['mismatch']}", flush=True)
    print(f"mqtt_up={stats['mqtt_up']} wifi_down={stats['wifi_down']} boot={stats['boot']}", flush=True)
    if xfer_vals:
        print(
            f"xfer/5s min={min(xfer_vals)} max={max(xfer_vals)} avg={sum(xfer_vals)/len(xfer_vals):.1f}",
            flush=True,
        )
        print(
            f"rxq min={min(rxq_vals)} max={max(rxq_vals)}",
            flush=True,
        )
        # Idle probe ~10/5s; under MQTT/wifi tens–hundreds OK; thousands = READY ignored.
        if max(xfer_vals) > 2000:
            print("WARN: xfer/5s very high — READY may be ignored by master", flush=True)
    fail = stats["twdt"] > 0 or stats["panic"] > 0 or stats["guru"] > 0 or stats["boot"] > 0
    print("RESULT=" + ("FAIL" if fail else "PASS"), flush=True)
    sys.exit(1 if fail else 0)
'@ | Set-Content -Encoding utf8 $script

$floodFlag = if ($UartFlood) { "1" } else { "0" }
Write-Host "Running stress ${Seconds}s on $Port ..."
& $Py $script $Port $Seconds $floodFlag $IntervalMs
exit $LASTEXITCODE
