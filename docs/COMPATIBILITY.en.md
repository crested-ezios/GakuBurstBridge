[简体中文](COMPATIBILITY.md) | **English** | [日本語](COMPATIBILITY.ja.md)

# Version and Component Relationships

| Item | Current Relationship |
| --- | --- |
| Platform | Windows x64; the native implementation explicitly requires 64-bit pointers. |
| GakuMotion | Loads the library and provides actor poses, lifecycle, and backend options; must use the Bridge release paired in its release notes. |
| GakuLoader | Hosts GakuMotion; Bridge does not directly depend on the Loader SDK and is not scanned as a standalone plugin target. |
| Bridge C ABI | Supports both v2 single-actor and v3 multi-context function tables. Both interfaces share the v2 payload, and callers validate the size/version of each table and payload. |
| Current reference profile | `gakumas-burst-20261008-windows-x64`, containing SSE/AVX reference entrypoints and ABI offsets; this date is not the game's release version number. |
| Tool dependencies | Python is only needed for maintenance tools, and MSVC/SDK only for building from source; general users do not need them at runtime. |
