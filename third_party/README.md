# third_party

Vendored upstream code used by embed-framework. These are ESP-IDF components
discovered via `EXTRA_COMPONENT_DIRS` in the root `CMakeLists.txt`.

| Dir | Upstream | Our wrapper |
|-----|----------|-------------|
| `libcoap/` | libcoap 4.3.5 (BSD-2-Clause) | `components/embed_coap` |
| `lua54/` | Lua 5.4.9 (MIT) | `components/embed_lua` |

Do not put Cogitor / product logic here. Local patches vs upstream belong in the
vendor tree with a short note in that component’s `CMakeLists.txt` / `LICENSE`.
