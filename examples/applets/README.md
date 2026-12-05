# Sample script applets

Install via RPC `applet` / `action=install` (device downloads HTTPS URL).

## hello-lua

- Artifact: `main.lua`
- Manifest: `lang: lua`

```json
{
  "action": "install",
  "name": "hello-lua",
  "lang": "lua",
  "url": "https://…/main.lua",
  "sha256": "<64 hex>",
  "size": <bytes>,
  "manifestUrl": "https://…/manifest.json",
  "manifestSha256": "<64 hex>"
}
```

Then `{"action":"start","name":"hello-lua"}`.

## hello-wasm

- Artifact: `main.wasm` (exports `start`, `tick`; optional imports `env.log`, `env.delay_ms`)
- Manifest: `lang: wasm`
- Regenerate binary: `python tools/gen_minimal_wasm.py`

Signature fields optional while `CONFIG_EMBED_APPLET_REQUIRE_SIGNATURE=n`.
