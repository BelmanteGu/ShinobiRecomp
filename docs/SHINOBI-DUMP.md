# Shinobi dump analysis (M1)

Facts about the dump used by this port. No game content is stored here, only measurements. Extracted data lives in
`private/shinobi/` (gitignored).

## Dump

| Item | Value |
|------|-------|
| Game | SHINOBI: Art of Vengeance (Switch) |
| Base title ID | `010046701B488000` (v0, 2.8 GB NSP, **sparse**: needs the update) |
| Update title ID | `010046701B488800` (v65536 = 1.01, 4.5 GB NSP) |
| DLC | `010046701B489003` (outfit and amulet, not needed for boot) |
| Used | base + update 1.01 together; the base alone is refused by the importer |

## Result of the import

Tool: `nximport` from the Mario Wonder reference (`android/wonder/importer`), built outside the reference tree
(`--exefs`). Both NSPs plus `prod.keys`/`title.keys` import in 84.8 s.

| Output | Size | Notes |
|--------|------|-------|
| `analysis/main.bin` | 83.9 MB | game executable (NSO decompressed) |
| `analysis/sdk.bin` | 11.8 MB | Nintendo SDK |
| `analysis/subsdk0.bin` | 5.7 MB | extra module |
| `exefs/{main,sdk,subsdk0}` | 41.6 / 6.0 / 3.4 MB | raw NSOs for the recompiler |
| `extract/romfs/` | 640 files, 6.40 GB | Unity `Data/` tree |

## Engine

| Finding | Evidence |
|---------|----------|
| **Unity 2021.3.45f1** | version string in `Data/globalgamemanagers` |
| **IL2CPP** | `Managed/Metadata/global-metadata.dat`, magic `fab11baf`, metadata **version 31**; IL2CPP symbol names in `main.bin` |
| **NVN graphics** | 537 `nvn` string hits in `main.bin`; no Vulkan path in the Switch build |
| Switch player | build path `SwitchPlayer.nss` in the binary |

## Consequences

- Same family as `reference/CastlevaniaRecomp` (Unity il2cpp on Switch). Its il2cpp-names work and Android fixes are
  the closest model; the Wonder reference supplies the NVN-on-Vulkan replay and platform layers.
- Game logic is IL2CPP-generated C++ compiled into `main`; the recompiler works on that, guided by the metadata.
- Graphics go through NVN, so the shader path is Maxwell to SPIR-V (see `docs/REFERENCES.md`).

## Next (M2)

Run the recompiler from the reference on `exefs/main` and `exefs/sdk`, build on Apple Silicon.
