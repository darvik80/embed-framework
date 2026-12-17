from pathlib import Path

here = Path(__file__).resolve().parent
src = here / "cat.jpg"
dst = here / "cat_jpg.inc"
data = src.read_bytes()
lines = []
for i in range(0, len(data), 16):
    chunk = data[i : i + 16]
    lines.append(", ".join(f"0x{b:02x}" for b in chunk) + ",")
dst.write_text(
    f"// auto-generated from cat.jpg ({len(data)} bytes) — do not edit\n"
    "static constexpr unsigned char kCatJpg[] = {\n"
    + "\n".join(lines)
    + "\n};\n"
    "static constexpr size_t kCatJpgLen = sizeof(kCatJpg);\n",
    encoding="utf-8",
)
print(f"wrote {dst.name} ({len(data)} bytes)")
