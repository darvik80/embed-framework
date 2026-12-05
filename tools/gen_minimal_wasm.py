#!/usr/bin/env python3
"""Write a tiny WASM module: export start() and tick()->i32."""
from pathlib import Path

# (module
#   (func (export "start"))
#   (func (export "tick") (result i32) (i32.const 1)))
blob = bytes(
    [
        0x00,
        0x61,
        0x73,
        0x6D,
        0x01,
        0x00,
        0x00,
        0x00,
        # type: []->[] , []->[i32]
        0x01,
        0x08,
        0x02,
        0x60,
        0x00,
        0x00,
        0x60,
        0x00,
        0x01,
        0x7F,
        # function
        0x03,
        0x03,
        0x02,
        0x00,
        0x01,
        # export
        0x07,
        0x10,
        0x02,
        0x05,
        0x73,
        0x74,
        0x61,
        0x72,
        0x74,
        0x00,
        0x00,
        0x04,
        0x74,
        0x69,
        0x63,
        0x6B,
        0x00,
        0x01,
        # code
        0x0A,
        0x09,
        0x02,
        0x02,
        0x00,
        0x0B,
        0x04,
        0x00,
        0x41,
        0x01,
        0x0B,
    ]
)

out = Path(__file__).resolve().parents[1] / "examples" / "applets" / "hello-wasm" / "main.wasm"
out.parent.mkdir(parents=True, exist_ok=True)
out.write_bytes(blob)
print(f"wrote {out} ({len(blob)} bytes) sha256 follows")
import hashlib

print(hashlib.sha256(blob).hexdigest())
