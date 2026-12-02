# Engine data format (build directory)

The pipeline writes one directory per build, e.g. `data/build/hyg41/`:

| File | Purpose |
|---|---|
| `stars.scst` | Star records the engine loads (binary, memory-mappable) |
| `stars.phys` | Per-star physical parameters (Teff, radius, luminosity), same order as `stars.scst` |
| `labels.json` | Names for labelled stars, keyed by record index |
| `labels.tsv` | The same labels as UTF-8 TSV (read by the engine) |
| `stars.info.tsv` | Catalogue metadata for every record, same order as `stars.scst` (detail panel) |
| `manifest.json` | Provenance, attribution, counts, bounds |
| `stars.parquet` | Full canonical table, including stars with no distance (tooling only) |
| `preview_*.png` | Quick-look images |

## Coordinate frame

Heliocentric Galactic Cartesian, in **parsecs**, with the Sun at the origin:
- **+X** toward the Galactic centre (l = 0°, b = 0°)
- **+Y** toward l = 90° (direction of Galactic rotation)
- **+Z** toward the North Galactic Pole (b = +90°)

It is right-handed. The ICRS → Galactic rotation is the Hipparcos/Gaia matrix A_G′.

## `stars.scst` (version 1, little-endian)

Header, 32 bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | char[4] | magic `"SCST"` |
| 4 | u16 | version = 1 |
| 6 | u16 | header size in bytes = 32 (records start here) |
| 8 | u64 | record count |
| 16 | u32 | record size in bytes = 20 |
| 20 | u32 | frame: 1 = heliocentric Galactic, parsecs |
| 24 | u8[8] | reserved, zero |

Record, 20 bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | f32 ×3 | x, y, z (pc) |
| 12 | f32 | absolute magnitude (V for Hipparcos/HYG, G for Gaia) |
| 16 | u8 ×3 | r, g, b: sRGB-encoded **hue only** (brightest channel = 255), from a blackbody at Teff |
| 19 | u8 | flags (low 8 bits of `StarFlags`, see below) |

Records are sorted by **ascending absolute magnitude** (most luminous first). This means a prefix of the file is a valid level-of-detail subset.

Brightness at render time is the apparent magnitude from the camera: `m = M + 5·log10(d_pc) − 5`.

Flags: `1` no distance (never exported), `2` the Sun, `4` named, `8` colour estimated from spectral type, `16` variable, `32` multiple-star component.

## `stars.phys` (version 1, little-endian)

The header is 32 bytes: magic `"SCPH"`, u16 version = 1, u16 header size = 32, u64 count, u32 record size = 16, then 12 reserved bytes.

Each record is 16 bytes, with record *i* describing star *i* in `stars.scst`:

| Offset | Type | Field |
|---|---|---|
| 0 | f32 | effective temperature, K |
| 4 | f32 | radius, solar radii (estimated; floored at 0.008) |
| 8 | f32 | bolometric luminosity, solar units (estimated) |
| 12 | f32 | reserved |

These are estimates from photometry. Luminosity is M_V plus the Torres (2010) bolometric correction, and radius follows from Stefan–Boltzmann. They are typically good to tens of percent, and less reliable for cool M dwarfs.

## `labels.json`

A JSON array of `{index, name, designation, hip, constellation, spectral_type, dist_pc, app_mag}`. `index` is the record index in `stars.scst`. `name` is the IAU proper name or null. `designation` is the best catalogue designation, e.g. `α CMa` or `HIP 70890`.

## `labels.tsv`

UTF-8, tab-separated, one header row. Columns: `index name designation constellation spectral_type dist_pc app_mag`. An empty field means null. It has the same rows as `labels.json`.

## `stars.info.tsv`

UTF-8, tab-separated, one header row, one row per record in `stars.scst` order (row *i* describes record *i*). Columns: `index hip hd name designation constellation spectral_type app_mag ra_deg dec_deg`. An empty field means null. `spectral_type` is as catalogued (Morgan-Keenan, e.g. `G2V`, `M2Iab:`). `app_mag` is as seen from Earth. RA and Dec are ICRS degrees. The engine treats this file as optional and ignores it when its row count differs from the catalogue.

## Planned (not yet implemented)

- An octree-tiled variant for Gaia-scale builds (each node a small SCST-like block, brightest first), streamed from disk.
- Merged builds: Gaia stars plus Hipparcos bright stars, deduplicated with a cross-match.
