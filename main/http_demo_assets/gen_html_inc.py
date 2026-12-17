from pathlib import Path
here = Path(r"D:\Projects\cpp\embed-dev\embed-framework\main\http_demo_assets")
data = (here / "index.html").read_bytes()
lines = []
for i in range(0, len(data), 16):
    chunk = data[i : i + 16]
    lines.append(", ".join(f"0x{b:02x}" for b in chunk) + ",")
out = (
    f"// auto-generated from index.html ({len(data)} bytes) — do not edit\n"
    "static constexpr unsigned char kIndexHtmlBytes[] = {\n"
    + "\n".join(lines)
    + "\n};\n"
    "static constexpr size_t kIndexHtmlLen = sizeof(kIndexHtmlBytes);\n"
)
(here / "index_html.inc").write_text(out, encoding="utf-8")
print(f"html {len(data)} bytes -> index_html.inc (byte array)")
