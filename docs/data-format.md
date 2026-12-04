# Engine data format (build directory)

The pipeline writes one directory per build, e.g. `data/build/hyg41/`:

| File | Purpose |
|---|---|
| `stars.scst` | Star records the engine loads (binary, memory-mappable) |
| `stars.phys` | Per-star physical parameters (Teff, radius, luminosity), same order as `stars.scst` |
| `labels.json` | Names for labelled stars, keyed by record index |
| `labels.tsv` | The same labels as UTF-8 TSV (read by the engine) |
| `stars.info.tsv` | Catalogue metadata for every record, same order as `stars.scst` (detail panel) |
| `manifest.json` | Provenance, attribution, counts, bounds (and an `enrichment` section) |
| `stars.simbad.tsv` | *Enrichment:* SIMBAD names, object type, spectral type, RV, Teff/log g/[Fe/H], identifiers |
| `planets.tsv` | *Enrichment:* known exoplanets and TESS candidates, with their host's record index |
| `doubles.tsv` | *Enrichment:* double-star pairs of each star's system (WDS), with orbits (ORB6) |
| `solar_system.tsv` | *Enrichment:* the Sun's planets, dwarf planets, large minor bodies and major moons |
| `textures/` | *Enrichment:* global image maps of Solar System bodies |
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

## Enrichment files

Written by `sc-pipeline enrich` into an existing build. All of them are optional for the engine. They share these conventions:

- UTF-8, tab-separated, one header row. An empty field means null.
- `index` is the record index in `stars.scst`, so the files join to every other per-record file (`solar_system.tsv` has no `index`: see below).
- Unlike `stars.info.tsv`, the rows are **sparse**: only matched stars appear. A star can have several rows in `planets.tsv` and `doubles.tsv`. Rows are sorted by `index`.
- Raw downloads are cached in `data/raw/{simbad,planets,wds,solar}/`. `--refetch` downloads them again.
- Sources and their required credit lines are listed under `enrichment.attribution` in `manifest.json`.
- The engine (`engine/src/data/StarExtras.cpp`) finds columns by header name and ignores unknown ones, so new columns can be added without breaking it. Rows whose `index` is out of range are skipped; in `planets.tsv` they are kept with no host.

### `stars.simbad.tsv`

One row per record that SIMBAD resolved (about 99.8% of HYG). Matching uses catalogue numbers, never position: HIP first, then a component-specific GJ name, then HD and HR, then a plain GJ name. Because nothing depends on position, fast-moving nearby stars match as reliably as any other star.

| Column | Meaning |
|---|---|
| `index` | record index |
| `simbad_id` | SIMBAD main identifier, e.g. `* alf Cen A`, `NAME Proxima Centauri` |
| `otype`, `otype_label` | object type code and its description, e.g. `BY*` / `BY Dra Variable`, `WD*` / `White Dwarf` |
| `sp_type` | spectral type (SIMBAD's adopted value; may differ from `stars.info.tsv`) |
| `rv_kms` | radial velocity, km/s (positive = receding) |
| `nbref` | number of papers that mention the star in SIMBAD's bibliography |
| `ra_deg`, `dec_deg` | ICRS position at epoch J2000 |
| `pmra_masyr`, `pmdec_masyr`, `plx_mas` | proper motion (mas/yr) and parallax (mas) |
| `teff_k`, `logg`, `fe_h`, `fe_h_ref` | most recent published spectroscopic Teff (K), log g (cgs), [Fe/H] (dex), with the bibcode they come from |
| `gaia_dr3` | Gaia DR3 `source_id`: the key for the planned Gaia DR4 data |
| `tic` | TESS Input Catalog id(s), comma-separated |
| `wds`, `wds_comp` | Washington Double Star system key (e.g. `14396-6050`) and this star's component (`A`, `B`, `C`, `Aa`…) |
| `names` | proper names SIMBAD knows, `\|`-separated (e.g. `Rigil Kentaurus\|Rigel Kentaurus`) |
| `aliases` | up to 16 readable identifiers, `\|`-separated, best first (names, Bayer/Flamsteed, GJ, HD, HR, HIP, BD/CD, LHS…, Gaia DR3, TIC, 2MASS) |
| `dist_pc` | the record's distance (copied for convenience) |

### `planets.tsv`

One row per planet, candidate or substellar companion. There are three sources, merged without duplicates:

| `catalog` | Source | `status` values |
|---|---|---|
| `nasa` | NASA Exoplanet Archive, Planetary Systems Composite Parameters: one row per confirmed planet, with a self-consistent best parameter set | `confirmed`, `controversial` |
| `toi` | NASA Exoplanet Archive, TESS Objects of Interest with disposition PC or APC (awaiting confirmation; confirmed TOIs are already under `nasa`; false positives are dropped) | `candidate` |
| `exoplanet.eu` | The Extrasolar Planets Encyclopaedia: only objects NASA does not list. It is more inclusive: brown-dwarf companions up to ~60 Jupiter masses, free-floating planetary-mass objects, exocomets. Retracted entries are dropped | its own status in lower case (its public export currently holds only `confirmed`) |

The catalogues name planets differently (`ups And b` / `ups And Ab`, `eps Eri b` / `eps Eridani b`), so duplicates are found physically rather than by name. Two entries are the same planet when they have the same host (the same record, or within 5′, since a catalogue without proper motions can place a nearby star arcminutes off) and the same orbit (period within 3%, else semi-major axis within 10%, else the same planet letter when neither orbit is known). NASA takes precedence over exoplanet.eu, and exoplanet.eu over a TESS candidate.

`index` is the host star's record. It is **empty when the host is not in the build**: many TESS hosts are M dwarfs fainter than HYG's limit. Those rows still carry the host's own position (`host_x_pc…`), so a system can be placed without a record. Hosts are matched by the first of these that succeeds:

1. Gaia DR3 id
2. TIC id (both via `stars.simbad.tsv`)
3. HIP number
4. HD number
5. host name, against SIMBAD's names and aliases (`stars.simbad.tsv`) and the build's own names and designations
6. position, within 3″ plus 30 years of proper motion, with distances agreeing within 25%

`match` records which one was used, or `none`.

| Column | Meaning |
|---|---|
| `index` | host record index, or empty |
| `planet`, `host` | planet and host names as the source gives them (TOIs: `TOI-1234.01`, host `TIC n`). `host` is empty for free-floating objects |
| `kind` | `planet`; `brown dwarf` (mass, or minimum mass, at least 13 Jupiter masses, above the deuterium-burning limit); `free-floating planet` or `free-floating brown dwarf` (no host star); `exocomet` |
| `status`, `catalog` | see above |
| `discovery_method`, `disc_year`, `disc_facility` | e.g. `Radial Velocity`, `2016`, `European Southern Observatory` |
| `period_d` | orbital period, days |
| `a_au` | semi-major axis, AU |
| `ecc` | eccentricity |
| `incl_deg` | orbital inclination, degrees (90 = edge-on; transiting planets are near 90) |
| `radius_earth` | radius, Earth radii |
| `mass_earth`, `mass_kind` | mass in Earth masses. `mass_kind` is `mass` (true mass), `msini` (minimum mass from radial velocity; the true mass is larger) or `estimated` (from a mass–radius relation) |
| `eq_temp_k` | equilibrium temperature, K |
| `insol_earth` | stellar flux received, relative to Earth |
| `density_gcc` | bulk density, g/cm³ |
| `host_sp_type`, `host_teff_k`, `host_radius_rsun`, `host_mass_msun`, `host_age_gyr`, `host_fe_h` | host star parameters from the planet source |
| `sys_stars`, `sys_planets` | number of stars and planets in the system (`sys_planets` for TOIs counts that star's candidates) |
| `circumbinary` | 1 if the planet orbits a binary |
| `host_ra_deg`, `host_dec_deg`, `host_dist_pc` | host position (ICRS degrees) and distance |
| `host_x_pc`, `host_y_pc`, `host_z_pc` | host position in the build's Galactic frame, parsecs |
| `match` | `gaia`, `tic`, `hip`, `hd`, `name`, `position` or `none` |

Any numeric column may be empty when the source does not give a value.

### `doubles.tsv`

A record belongs to a Washington Double Star (WDS) system when SIMBAD lists a `WDS J…` identifier for it (`stars.simbad.tsv` `wds`). Every pair measured in that system is attached to **each** member record, and `self_comp` says which component the record is. So α Cen A, B and Proxima (C) all list the AB and AC pairs. Where the Sixth Orbit Catalog (ORB6) has an orbit for a pair, its elements are filled in.

| Column | Meaning |
|---|---|
| `index` | record index |
| `wds`, `self_comp` | system key and this record's component |
| `discoverer` | WDS discoverer code, e.g. `AGC 1` (Alvan Clark, who found Sirius B) |
| `pair` | which components the pair joins, e.g. `AB`, `AC`, `Ba,Bb` |
| `first_obs`, `last_obs`, `nobs` | years of the first and last measurements, and how many there are |
| `pa_deg` | position angle at the last observation, degrees (north through east) |
| `sep_arcsec` | angular separation at the last observation. WDS gives at most 999.9″; wider pairs are measured from the two components' positions when both are records, else left empty |
| `sep_au` | projected separation, AU (a lower limit on the true separation) |
| `mag1`, `mag2` | magnitudes of the pair's two components |
| `sp_type` | spectral type(s), as WDS gives them |
| `optical` | 1 if WDS notes that proper motions show the pair is a chance alignment, not physical |
| `period_yr`, `a_arcsec`, `a_au` | orbit: period in years, semi-major axis in arcseconds and AU |
| `ecc`, `incl_deg`, `node_deg`, `omega_deg` | orbit: eccentricity, inclination, ascending node, argument of periastron |
| `orbit_grade` | ORB6 grade: 1 definitive … 5 indeterminate. 8 = interferometric, 9 = astrometric |
| `orbit_ref` | ORB6 reference code |

AU values use one distance per system (its most luminous member's), so every member reports the same value for the same pair.

### `solar_system.tsv`

One row per body: 8 planets, the 5 dwarf planets, 3 large asteroids, 4 large trans-Neptunian objects and the 22 largest moons. The Sun itself is the HYG record "Sol" and has no row. Each row gives orbital elements that place the body on any date, physical parameters, orientation and appearance. The engine propagates the elements to the viewing date and converts the positions to the Galactic frame above.

**Orbits.** Positions come from Keplerian elements that change linearly with time: element(t) = element + rate · (t − `epoch_jd`), with t a Julian date (TDB). Kepler's equation then gives the position in the reference plane (`frame`):

- `ecliptic`: the mean ecliptic and equinox of J2000. Rotate by the obliquity ε = 23.43928° to the ICRF equator.
- `laplace` and `equatorial`: a plane whose pole (ICRF) is `ref_pole_ra_deg`, `ref_pole_dec_deg`: a moon's local Laplace plane, or its planet's equator. The node is measured from the plane's ascending node on the ICRF equator, at RA = pole RA + 90°.

Then convert from ICRS to Galactic with A_G′. The accuracies of the sources apply: planets to the ephemeris accuracy of JPL's Table 1 (arcminutes, 1800–2050); minor bodies from osculating elements, which drift slowly away from their epoch; moons from JPL's mean elements, with the plane, eccentricity, phase and mean motion refitted to JPL Horizons around 2026-01-01 (the moons' `epoch_jd`): within about 1° along the orbit for several years either side, except Mimas, whose resonance with Tethys makes it swing back and forth by tens of degrees over decades.

| Column | Meaning |
|---|---|
| `id`, `name` | lower-case key and display name |
| `kind` | `planet`, `dwarf planet`, `asteroid`, `trans-Neptunian object` or `moon` |
| `parent` | the body it orbits: `sun`, or a planet's or dwarf planet's `id` |
| `orbit_of` | `body`: the elements are the body's own orbit about `parent`. `barycentre`: they are the orbit of the barycentre of the body and its moons (Earth–Moon, Pluto–Charon). The body sits at the barycentre minus its moons' mass-weighted offsets |
| `frame`, `ref_pole_ra_deg`, `ref_pole_dec_deg` | reference plane of the elements (above) |
| `epoch_jd` | epoch of the elements, Julian date (TDB) |
| `a_au`, `ecc`, `incl_deg`, `node_deg`, `peri_deg`, `mean_anom_deg` | semi-major axis (AU), eccentricity, inclination, longitude of the ascending node, argument of periapsis, mean anomaly, at the epoch |
| `a_rate_au_d`, `ecc_rate_d`, `incl_rate_deg_d`, `node_rate_deg_d`, `peri_rate_deg_d` | rates of change per day |
| `mean_motion_deg_d` | rate of the mean anomaly, degrees per day |
| `radius_km`, `eq_radius_km` | mean and equatorial radius |
| `shape_a_km`, `shape_b_km`, `shape_c_km` | triaxial semi-axes along the body's x (prime meridian), y and z (pole) axes, for a body drawn as an ellipsoid (Haumea, from the 2017 occultation); empty for a sphere |
| `mass_kg` | mass (empty if unknown) |
| `albedo`, `abs_mag` | geometric albedo; absolute magnitude H (planets: V(1,0)) |
| `rot_period_h` | sidereal rotation period, hours; negative for retrograde rotation |
| `pole_ra_deg`, `pole_dec_deg`, `w0_deg`, `w_rate_deg_d` | IAU rotation model (constant terms): north pole (ICRF) and prime meridian W = W0 + rate · (JD − 2451545.0). Haumea's is not IAU: the pole of its ring, with an unknown meridian |
| `synchronous` | 1: a moon with no IAU model, which keeps one face to its planet |
| `color_r`, `color_g`, `color_b` | mean colour (sRGB, 0–255): from the image map, or from published photometry |
| `texture` | global image map in `textures/` (equirectangular, planetocentric east longitude −180° at the left edge, 0 at the centre); empty if no map exists |
| `texture_synthetic` | 1: the map is illustrative, synthesized from Pluto's and Triton's terrain (below); 0: a real map |
| `night_texture`, `cloud_texture` | Earth's city lights and clouds |
| `ring_texture`, `ring_inner_km`, `ring_outer_km` | Saturn's rings: radial colour and opacity strip, inner to outer edge |
| `atmo_r`, `atmo_g`, `atmo_b`, `atmo_strength` | atmosphere rim colour (linear RGB) and strength; empty if none |
| `source` | where the row's data came from |

Bodies without a real map are drawn in their mean colour, except the trans-Neptunian dwarf planets (Eris, Makemake, Haumea, Gonggong, Quaoar, Orcus, Sedna). No spacecraft has imaged them, and they are given illustrative maps (`texture_synthetic` = 1, labelled as such in the engine). Each one is mixed from Pluto's and Triton's real mosaics, the only bodies of the kind seen up close. Twelve copies, each turned by its own random rotation and bent by a little noise, are blended by a smooth noise mask, using only each mosaic's imaged, detailed parts. The mix is then tinted to the body's photometric mean colour, with a per-body contrast (Eris's frost is nearly uniform). The random numbers come from the body's name, so the maps are the same on every build (`enrich/solar_synth.py`). Other bodies without a map (the large asteroids Pallas and Hygiea, Proteus) stay in their mean colour.

The planets' and the Moon's maps are Solar System Scope's 2k maps. The moons', dwarf planets' and asteroids' maps (`<id>_map.jpg`, at most 2048 × 1024) are made from the USGS Astrogeology and NASA/JPL mission mosaics (Voyager, Galileo, Cassini, New Horizons, Dawn, Viking): shifted to the longitude convention above, unimaged areas filled with the imaged surface's mean, and each band scaled so the area-weighted mean is the body's photometric mean colour (which tints the greyscale mosaics). Voyager saw only the southern hemispheres of Uranus's moons and of Triton, and New Horizons could not see Pluto's and Charon's far south (then in winter night); the rest is that flat mean. Titan has none: its surface maps are taken in the infrared, through haze the eye cannot see past.

## Planned (not yet implemented)

- An octree-tiled variant for Gaia-scale builds (each node a small SCST-like block, brightest first), streamed from disk.
- Merged builds: Gaia stars plus Hipparcos bright stars, deduplicated with a cross-match.
