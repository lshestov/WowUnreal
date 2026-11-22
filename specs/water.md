# Water Rendering

## Goal
Render outdoor water, lava and slime from both terrain liquid formats in the Wrath client.

## Context
- The ADT parser reads MH2O layers and older MCNK/MCLQ layers into the same chunk data. A terrain chunk can use both.
- Terrain rendering in `Source/WowWorld/`
- Materials in `Source/WowAssets/` or Content/
- `LiquidType.dbc` defines liquid types (water, ocean, magma, slime)
- Reference: `pywowlib/file_formats/adt_chunks.py` for MH2O format

## Requirements

### MH2O Parsing (WowData)
1. Parse the MH2O chunk and retain any authored MCLQ layers in the same ADT.
2. Structure per chunk (each ADT has 16x16 = 256 chunks):
   - `SMLiquidChunk` — header with instance count + offset
   - `SMLiquidInstance` — liquid type, vertex format, min/max height, vertex data offset
   - Height map (9x9 or 5x5 float grid depending on flags)
   - Depth map (optional, for transparency)
   - Existence bitmap (8x8 bits — which sub-tiles have liquid)
3. Handle multiple liquid layers per chunk (rare but possible)

### Water Material (WowRenderer)
1. **Water** (type 0-3):
   - Animated UV scrolling (two scrolling normal maps)
   - Depth-based transparency (shallow = clear, deep = opaque blue)
   - Fresnel reflections (UE5 planar reflections or SSR)
   - Specular sun/moon highlights
   - Vertex color from depth map for shore blending
2. **Magma/Lava** (type 4-7):
   - Emissive orange/red material
   - Animated UV distortion
   - No transparency
   - Glow/bloom contribution
3. **Slime** (type 8-11):
   - Opaque green material
   - Slow animated UV scroll
   - Slight emissive

### Water Mesh Generation
1. Generate flat or height-mapped mesh per chunk where liquid exists
2. Use existence bitmap to only create geometry where water is present
3. Heights from MH2O height map (not flat — rivers have flowing heights)

### Ocean Plane
1. For ocean areas (detected via WDT ocean flag or liquid type), render a large flat plane at ocean height
2. Extends to horizon, below terrain

## Architecture

### New/Modified Files
- `WowData/Formats/AdtParser` — Add MH2O chunk parsing to existing ADT parser
- `WowData/Formats/AdtTypes.h` — Add `FMH2OHeader`, `FMH2OInstance`, `FMH2OChunkData`
- `WowWorld/WowWaterRenderer.h/.cpp` — Water mesh generation + component management
- `Content/Materials/M_WowWater` — Water material (or create via C++)
- `Content/Materials/M_WowLava` — Lava material
- `Content/Materials/M_WowSlime` — Slime material
- `WowData/Formats/DbcWrappers/LiquidTypeDbc.h` — Typed wrapper for LiquidType.dbc

## Acceptance Criteria
- [x] Windows Game and Editor targets build.
- [x] MH2O terrain loads at Crystal Lake, Lake Everstill and the Longshore coast.
- [x] Outdoor freshwater is visible at Crystal Lake, Lake Everstill and the legacy Serpent Lake shore.
- [x] The lake and ocean surfaces change over a half cycle and repeat after a full cycle.
- [x] Legacy water masks match the independent 636-tile fixture and the character can wade and swim at Serpent Lake.
- [ ] Water transparency varies with depth
- [ ] Lava renders with emissive glow (test: Burning Steppes or Blackrock)
- [x] The ocean is visible from the Longshore coast.
- [ ] Screenshot shows water with reflections/transparency at a lake

## Verification

For build 12340, run `WowUnreal.World.LegacyLiquidCoverage` in Unreal Editor with
`-wowdata="<client Data directory>"` and
`-wowliquidcatalog="<project>/Scripts/Verification/Fixtures/legacy-liquids-12340.tsv"`.
The fixture lists each terrain tile that contains visible MCLQ liquid and has no MH2O chunk.
It records the liquid IDs, layer counts, visible cell counts and a checksum of each layer's chunk index and 8×8 mask.
The check reads the user's MPQ files and compares the production ADT parser with those expectations.

In the installed client, scenarios 74 (Crystal Lake), 78 (Lake Everstill) and 79 (Longshore)
exercise MH2O in two zones and on the ocean coast. Scenario 80 (Serpent Lake) checks the
older MCLQ format from the dry bank through shallow water to swimming depth and back.
The wave checks compare the rendered surface after half and full cycles against a stationary shore.
WMO group liquids use a separate renderer.
