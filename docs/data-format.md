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
| `solar_system.tsv` | *Enrichment:* the Sun's planets, dwarf planets, notable small bodies and moons |
| `exoplanet_styles.tsv` | *Enrichment:* the illustrative look of each kind of exoplanet (`planet_class`) |
| `gaia_stars.scst` | *Enrichment:* Gaia DR3's stars to G = 12 that the catalogue lacks, as points (the `stars.scst` record format) |
| `sky_dome.scsk` | *Enrichment:* the sky dome: the glow of the stars fainter than every star drawn as a point (Gaia DR3) and of hydrogen (H-alpha), a Galactic map |
| `star_tree/` | *Star tree:* Gaia DR4's stars fainter than G = 12 (about two billion) as a brightest-first octree for the engine to stream (`sc-pipeline star-tree`; the engine streams it when run with `SC_TREE=1`, still experimental) |
| `textures/` | *Enrichment:* global image maps of Solar System bodies, and the exoplanet style maps |
| `shapes/` | *Enrichment:* shape models (meshes) of irregular Solar System bodies |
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
- Raw downloads are cached in `data/raw/{simbad,planets,wds,solar,nebulae,gaia_stars,gaia_sky,halpha,black_holes}/`. `--refetch` downloads them again.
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
| `radius_est_earth` | where `radius_earth` is empty: the radius estimated from the mass (Chen & Kipping 2017); a minimum mass gives a lower bound |
| `eq_temp_est_k` | where `eq_temp_k` is empty: the equilibrium temperature estimated from the insolation, else from the host and orbit (below) |
| `size_class`, `temp_class`, `planet_class` | the planet's class by size, by temperature, and the kind of world they make (below); empty for brown dwarfs and exocomets, or when nothing is known |
| `host_sp_type`, `host_teff_k`, `host_radius_rsun`, `host_mass_msun`, `host_age_gyr`, `host_fe_h` | host star parameters from the planet source |
| `sys_stars`, `sys_planets` | number of stars and planets in the system (`sys_planets` for TOIs counts that star's candidates) |
| `circumbinary` | 1 if the planet orbits a binary |
| `host_ra_deg`, `host_dec_deg`, `host_dist_pc` | host position (ICRS degrees) and distance |
| `host_x_pc`, `host_y_pc`, `host_z_pc` | host position in the build's Galactic frame, parsecs |
| `match` | `gaia`, `tic`, `hip`, `hd`, `name`, `position` or `none` |

Any numeric column may be empty when the source does not give a value.

**Classes** (`enrich/planet_classes.py`). The size class comes from the radius, or from `radius_est_earth`:

| `size_class` | Radius (R⊕) | |
|---|---|---|
| `sub-Earth` | < 0.8 | small rocky worlds |
| `Earth-size` | 0.8–1.25 | |
| `super-Earth` | 1.25–1.75 | rocky, below the radius valley (Fulton et al. 2017) |
| `mini-Neptune` | 1.75–4 | above the valley: a thick envelope of gas or water |
| `Neptune-size` | 4–8 | |
| `Saturn-size` | 8–12 | |
| `Jupiter-size` | ≥ 12, or no radius and at least 0.3 Jupiter masses | |
| `super-Jupiter` | at least 2 Jupiter masses, whatever the radius | |

Near the valley a measured density decides: at 1.75–2.5 R⊕, denser than 4.5 g/cm³ is rocky (a super-Earth, e.g. 55 Cancri e); at 1.25–1.75 R⊕, less dense than 2.5 g/cm³ has an envelope (a mini-Neptune). The temperature class comes from `eq_temp_k`, or `eq_temp_est_k` = 278.6 K · S^¼ from the insolation S, else T★ √(R★ / 2a) (a from Kepler's law if only the period is known). Both assume zero albedo and full heat redistribution, as the archives do: `ultra-hot` ≥ 2000 K, `hot` 1000–2000, `warm` 350–1000, `temperate` 175–350 (the habitable zone, whichever albedo the archive assumed), `cold` < 175.

`planet_class` combines them: rocky planets (sub-Earth to super-Earth) hotter than 1000 K are a `lava world`; otherwise `<temperature> small rocky world`, `<temperature> Earth-size world` or `<temperature> super-Earth`. Envelope planets are `<temperature> mini-Neptune` and `<temperature> Neptune` (ultra-hot counts as hot), and a cold Neptune is an `ice giant`. Giants are `<temperature> Saturn`, `<temperature> Jupiter` (e.g. `hot Jupiter`, `ultra-hot Jupiter`) and `<temperature> super-Jupiter`. With no temperature, the class is the size alone (`super-Earth`, `Jupiter`).

### `exoplanet_styles.tsv`

Written by the planets stage (`enrich/exo_maps.py`). No exoplanet's surface has been seen; the engine draws each planet with the illustrative map of its kind. One row per `planet_class` in `planets.tsv`:

| Column | Meaning |
|---|---|
| `planet_class` | the class (`planets.tsv`) |
| `style` | its style: `rock`, `rock_hazy` (temperate rocky worlds: a haze rim, no invented oceans), `ice` (cold rocky), `lava`, `ice_giant`, `neptune_temperate`, `neptune_warm`, `neptune_hot`, `jovian`, `saturnian`, `giant_warm` (white water clouds), `giant_hot` (dark), `giant_ultrahot` |
| `texture` | the style's map in `textures/` (`exo_<style>.jpg`, equirectangular, longitude −180° at the left) |
| `glow_texture`, `glow` | a map of light the planet gives off (molten cracks, a hot giant's thermal glow) and its strength; empty and 0 for none |
| `albedo` | geometric albedo typical of the kind (Sudarsky et al. 2000 for giants), for the brightness of the planet's point |
| `atmo_r`, `atmo_g`, `atmo_b`, `atmo` | atmosphere rim colour (linear RGB) and strength, as in `solar_system.tsv` |
| `color_r`, `color_g`, `color_b` | the map's mean colour (sRGB), for the planet's point and before its map loads |

The maps mix real Solar System terrain and cloud bands so that no source is recognisable: rocky styles mix Mercury's and the Moon's terrain (icy ones Europa's, Ganymede's and Callisto's) as the dwarf-planet maps are made; banded styles take Jupiter's, Saturn's or Neptune's band profile, move the bands in latitude, make their edges wavy and streaked, and colour them with a two-colour ramp for the kind. The engine turns and shades each planet's map from a seed, so no two planets of a kind look the same.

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

One row per body (106): the 8 planets; the 5 dwarf planets; large and notable small bodies (asteroids visited by spacecraft or imaged by radar, Psyche, Lucy's Jupiter trojans, two centaurs, five comets visited by spacecraft, Arrokoth, large trans-Neptunian objects, the three interstellar objects); the 22 largest moons, notable small moons (Saturn's ring moons, co-orbitals and trojans, Hyperion, Phoebe, Pluto's small moons, inner moons of Jupiter and Neptune, Nereid); and moons of small bodies (Dimorphos, Menoetius, Dysnomia, Weywot, Vanth). The Sun itself is the HYG record "Sol" and has no row. Each row gives orbital elements that place the body on any date, physical parameters, orientation and appearance. The engine propagates the elements to the viewing date and converts the positions to the Galactic frame above.

**Orbits.** Positions come from Keplerian elements that change linearly with time: element(t) = element + rate · (t − `epoch_jd`), with t a Julian date (TDB). Kepler's equation then gives the position in the reference plane (`frame`):

- `ecliptic`: the mean ecliptic and equinox of J2000. Rotate by the obliquity ε = 23.43928° to the ICRF equator.
- `laplace` and `equatorial`: a plane whose pole (ICRF) is `ref_pole_ra_deg`, `ref_pole_dec_deg`: a moon's local Laplace plane, or its planet's equator. The node is measured from the plane's ascending node on the ICRF equator, at RA = pole RA + 90°.

Then convert from ICRS to Galactic with A_G′.

A moon whose longitude librates in a resonance has a periodic term added to its mean anomaly: with w = 2π (t − `epoch_jd`) / `libration_period_d`, M(t) = `mean_anom_deg` + `mean_motion_deg_d` · (t − `epoch_jd`) + Σₖ₌₁³ (`libration_sink_deg` · sin kw + `libration_cosk_deg` · cos kw). These are Janus and Epimetheus (which swap orbits every four years), Tethys's and Dione's trojans (Telesto, Calypso, Helene, Polydeuces), Methone and Anthe (in resonance with Mimas) and Hyperion (with Titan). The columns are empty for every other body.

An orbit with `ecc` > 1 is hyperbolic (the interstellar objects): `a_au` is negative, and `mean_anom_deg` is the hyperbolic mean anomaly M = e sinh H − H (H the hyperbolic anomaly), zero at perihelion and growing at `mean_motion_deg_d` = k / |a|^1.5; the position is a·(cosh H − e), |a|·√(e² − 1)·sinh H in the orbit plane.

The accuracies of the sources apply:
- **Planets:** to the ephemeris accuracy of JPL's Table 1 (arcminutes, 1800–2050).
- **Minor bodies:** from osculating elements, which drift slowly away from their epoch.
- **Moons:** from JPL's mean elements, with the plane, eccentricity, phase and mean motion refitted to JPL Horizons around 2026-01-01 (the moons' `epoch_jd`). Most are within about 1° along the orbit for several years either side. The exceptions:
  - Mimas: its resonance with Tethys makes it swing back and forth by tens of degrees over decades.
  - Methone, Anthe and Hyperion: within about 10°.
  - Daphnis: Horizons' ephemeris ends with Cassini, so it is fitted a month before that (`epoch_jd` in December 2017).
  - Nereid: Horizons' osculating elements (its orbit is too eccentric for the refit).
  - Moons of small bodies: Horizons' satellite solutions, fitted the same way. Dimorphos is within a few degrees (its orbit precesses about oblate Didymos).

| Column | Meaning |
|---|---|
| `id`, `name` | lower-case key and display name |
| `kind` | `planet`, `dwarf planet`, `asteroid`, `centaur`, `trans-Neptunian object`, `comet`, `interstellar object` or `moon` |
| `category` | dynamical class of a body orbiting the Sun (below), or what sets a small moon apart (`F-ring shepherd`, `trojan of Dione (trailing, L5)`, `circumbinary (orbits Pluto and Charon)`, `DART impact target (2022)`, ...); empty for planets and major moons |
| `parent` | the body it orbits: `sun`, or another row's `id` (a planet, dwarf planet, asteroid or trans-Neptunian object) |
| `orbit_of` | `body`: the elements are the body's own orbit about `parent`'s centre. `barycentre`: for a body orbiting the Sun, they are the orbit of the barycentre of the body and its moons (Earth–Moon, Pluto–Charon, Orcus–Vanth, Patroclus–Menoetius), and the body sits at the barycentre minus its moons' mass-weighted offsets; for a moon (Nix, Hydra, Kerberos, Styx), they are its orbit about that barycentre of its parent's system |
| `frame`, `ref_pole_ra_deg`, `ref_pole_dec_deg` | reference plane of the elements (above) |
| `epoch_jd` | epoch of the elements, Julian date (TDB) |
| `a_au`, `ecc`, `incl_deg`, `node_deg`, `peri_deg`, `mean_anom_deg` | semi-major axis (AU), eccentricity, inclination, longitude of the ascending node, argument of periapsis, mean anomaly, at the epoch |
| `a_rate_au_d`, `ecc_rate_d`, `incl_rate_deg_d`, `node_rate_deg_d`, `peri_rate_deg_d` | rates of change per day |
| `mean_motion_deg_d` | rate of the mean anomaly, degrees per day |
| `libration_period_d`, `libration_sin1_deg` … `libration_cos3_deg` | a resonant moon's periodic term in the mean anomaly (above); empty for other bodies |
| `radius_km`, `eq_radius_km` | mean and equatorial radius |
| `shape_a_km`, `shape_b_km`, `shape_c_km` | half-extents along the body's x (prime meridian), y and z (pole) axes. With a `shape_file`, those of the mesh. Otherwise the triaxial ellipsoid the body is drawn as: Haumea (2017 occultation), Pluto's small moons (Weaver et al. 2016), and NAIF's radii for Saturn's smallest moons and Psyche. Empty for a sphere |
| `shape_file` | the body's mesh in `shapes/` (below); empty if none. `radius_km` is then the mesh's volume-equivalent radius |
| `mass_kg` | mass (empty if unknown) |
| `albedo`, `abs_mag` | geometric albedo; absolute magnitude H (planets: V(1,0)) |
| `rot_period_h` | sidereal rotation period, hours; negative for retrograde rotation |
| `pole_ra_deg`, `pole_dec_deg`, `w0_deg`, `w_rate_deg_d` | rotation model (constant terms): north pole (ICRF) and prime meridian W = W0 + rate · (JD − 2451545.0). With no pole, the engine spins the body at `w_rate_deg_d` about its orbit's pole |
| `synchronous` | 1: a moon with no rotation model, which keeps one face to its parent |
| `rotation_model` | where the rotation comes from. `IAU`: the WGCCRE table (Haumea's is the pole of its ring, with an unknown meridian). `IAU (NAIF PCK)`: NAIF's pck00011, the same models with their radii (small moons, visited asteroids and comets). `published pole and period`: Bennu, Ryugu, Didymos, Arrokoth, whose prime meridian is the shape model's own but whose phase on a date is unknown. `synchronous`. `approximate`: the orbit's pole and the light-curve period. `chaotic`: Hyperion, tumbling, drawn without spin. `unknown`: no period |
| `color_r`, `color_g`, `color_b` | mean colour (sRGB, 0–255): from the image map, or from published photometry |
| `texture` | global image map in `textures/` (equirectangular, planetocentric east longitude −180° at the left edge, 0 at the centre); empty if no map exists |
| `texture_synthetic` | 1: the map is illustrative, synthesized from Pluto's and Triton's terrain (below); 0: a real map |
| `night_texture`, `cloud_texture` | Earth's city lights and clouds |
| `ring_texture`, `ring_inner_km`, `ring_outer_km` | Saturn's rings: radial colour and opacity strip, inner to outer edge |
| `atmo_r`, `atmo_g`, `atmo_b`, `atmo_strength` | atmosphere rim colour (linear RGB) and strength; empty if none |
| `source` | where the row's data came from |

Bodies without a real map are drawn in their mean colour, except the trans-Neptunian dwarf planets (Eris, Makemake, Haumea, Gonggong, Quaoar, Orcus, Sedna). No spacecraft has imaged them, and they are given illustrative maps (`texture_synthetic` = 1, labelled as such in the engine). Each one is mixed from Pluto's and Triton's real mosaics, the only bodies of the kind seen up close. Twelve copies, each turned by its own random rotation and bent by a little noise, are blended by a smooth noise mask, using only each mosaic's imaged, detailed parts. The mix is then tinted to the body's photometric mean colour, with a per-body contrast (Eris's frost is nearly uniform). The random numbers come from the body's name, so the maps are the same on every build (`enrich/solar_synth.py`). Other bodies without a map (the large asteroids Pallas and Hygiea, the small bodies and small moons) stay in their mean colour. For the small bodies this comes from their taxonomic type (S: tan, C and B: dark grey, comet nuclei: near-black, Arrokoth: red).

**Categories** of bodies orbiting the Sun (`category`) start from the Small-Body Database's orbit class:
- Near-Earth asteroids: Atira, Aten, Apollo or Amor.
- Mars-crossers.
- The main belt, split at the Kirkwood gaps: `inner` (< 2.5 AU), `middle` (< 2.82 AU) and `outer`; Hildas (3.7–4.2 AU) and Cybeles (3.27–3.7 AU) are taken from it.
- Jupiter trojans: `leading, L4` or `trailing, L5`, by mean longitude relative to Jupiter's.
- Centaurs.
- Jupiter-family, Halley-type, Encke-type and long-period comets.
- Interstellar objects (hyperbolic orbits).
- Trans-Neptunian objects:
  - plutinos (a 39–40 AU, 3:2 resonance with Neptune) and twotinos (47.4–48.4 AU, 2:1);
  - the classical Kuiper belt (a 40–47.4 AU, e < 0.24), `cold` if i < 5° and e < 0.1, else `hot`;
  - the `scattered disc` (perihelion under 40 AU);
  - `detached` objects, and `sednoid`s (perihelion beyond 50 AU).

**Shape models** (`shapes/<id>.obj`, `enrich/solar_shapes.py`) are Wavefront OBJ:
- Format: `v x y z` lines, then `f i j k` triangles, with vertices numbered from 1.
- Frame and units: kilometres in the body-fixed frame of the rotation model (x toward the prime meridian, z toward the north pole, y 90° east), so the mesh turns with `pole_ra_deg` … `w_rate_deg_d`, or as a synchronous moon facing its parent.
- Winding: triangles are counter-clockwise seen from outside.
- Size: about 2,700 to 50,000 triangles each.

There are 41, from the PDS Small Bodies Node and JAXA:
- Saturn's small moons (Thomas et al. 2018, Cassini); Phoebe, Phobos, Eros and Itokawa (Gaskell).
- Deimos, Ida, Gaspra and Mathilde (Thomas); Amalthea, Thebe, Larissa, Proteus and Halley (Stooke).
- Lutetia and Šteins (Rosetta); Tempel 1 and Hartley 2 (Deep Impact); Wild 2 (Stardust); 67P (Rosetta).
- Ryugu (Hayabusa2); Didymos and Dimorphos (DART); Arrokoth (New Horizons).
- Bennu, Apophis, Toutatis, Geographos, Castalia, Golevka and Kleopatra (radar).

Grid models (a radius on a latitude–longitude grid) become a closed mesh with one vertex at each pole. Their longitudes are read east- or west-positive as each source states (Stooke: west for planetary satellites, east for asteroids and comets). Deimos's west-positive longitudes are assumed.

The planets' and the Moon's maps are Solar System Scope's 2k maps. The moons', dwarf planets' and asteroids' maps (`<id>_map.jpg`, at most 2048 × 1024) are made from the USGS Astrogeology and NASA/JPL mission mosaics (Voyager, Galileo, Cassini, New Horizons, Dawn, Viking): shifted to the longitude convention above, unimaged areas filled with the imaged surface's mean, and each band scaled so the area-weighted mean is the body's photometric mean colour (which tints the greyscale mosaics). Voyager saw only the southern hemispheres of Uranus's moons and of Triton, and New Horizons could not see Pluto's and Charon's far south (then in winter night); the rest is that flat mean. Titan has none: its surface maps are taken in the infrared, through haze the eye cannot see past.

### `nebulae.tsv` and `textures/neb_*.png`

Every named nebula and galaxy in the sky as an image card (34 of them): one picture per object, placed at its distance and real size, facing the Sun. It is exact from near Earth and fades as the view swings away from Earth's line of sight; the engine travels to a nebula along that line and holds the view on it. Objects in other galaxies (the Magellanic Clouds, the Tarantula Nebula, M31, M33) are beyond the camera's reach, so the engine points the scope at them instead. The two dark clouds (the Coalsack, the Pipe Nebula) have no image: a card adds light and cannot show darkness, and the stars behind them are already missing from the sky. Their rows give a name, a place, an extent and a description, and `texture` is empty. One row per object; no `index` column, since these are not stars.

| Column | Meaning |
|---|---|
| `id` | short id (`m42`, `ngc7293`, ...) |
| `name`, `aliases` | display name; other names, comma-separated |
| `kind` | e.g. `emission nebula (H II region)`, `planetary nebula`, `supernova remnant`, `galaxy (satellite of the Milky Way)` |
| `galaxy` | `1` for an object in another galaxy (out of the camera's reach), else `0` |
| `simbad_id` | SIMBAD's main identifier |
| `ra_deg`, `dec_deg` | ICRS centre of the image (refitted to Gaia, below) |
| `dist_pc`, `dist_ref` | distance, and where it comes from: a Gaia parallax via SIMBAD (of the central star, or of the ionising cluster for H II regions), or a published distance (the Clouds: eclipsing binaries) |
| `width_arcmin`, `height_arcmin` | the image's angular size: its gnomonic half-width is tan(width / 2) |
| `north_deg` | celestial north, degrees clockwise of the image's vertical (east is then 90° counter-clockwise of north, as on the sky) |
| `vmag` | the integrated V magnitude of the card's light, which sets its brightness (a Magellanic Cloud's measured from the sky dome, Andromeda's and Triangulum's catalogued, a nested photograph's from the card it lies in, a photograph with neither (the Rosette) from the dome's hydrogen glow, as drawn, under its window; empty for survey cards, fitted to the dome, below) |
| `peak` | the surface brightness of a texel of 255, in the sky dome's units: 10^(−0.4 (S − 20)), S in V mag/arcsec² |
| `expose_peak` | survey cards only: the brighter of `peak` and the dome's brightest hydrogen glow as drawn under the card's window (in a channel, as `peak`); the engine exposes a view held on the card for it (empty: `peak`) |
| `max_boost` | the most the engine stretches a view held on the card (empty: its own limit, 1000); set for the Cygnus Loop (30), a faint card beside the much brighter glow of Cygnus X, which would burn out |
| `texture` | file in `textures/` (empty: a dark cloud) |
| `description` | a few sentences about the object, for the engine's panel |
| `credit`, `licence`, `source_url` | the image's credit line (to be shown with it), its licence and its page |
| `stars_masked`, `astrometry_stars`, `astrometry_rms_px` | build diagnostics: foreground stars removed, Gaia stars the astrometry was fitted to, the fit's residual |

Each texture is an 8-bit sRGB PNG, up to 2048 pixels on its long side (the Clouds' larger, below), row 0 at the top. The pipeline, for a nebula:

1. **Image:** a curated observatory photograph (ESO or NOIRLab, CC BY 4.0) where one is listed, otherwise DSS2 colour from CDS hips2fits. The observatory page gives the centre, field of view, orientation and credit.
2. **Astrometry:** stars detected in the image are matched to Gaia DR3 (by voting on pair offsets), and the centre, scale and rotation are refitted (Gauss–Newton). The pages' values can be off by tens of pixels.
3. **Stars out:** every Gaia star (G < 18) in the frame is masked, with a radius growing with its brightness, and filled from its surroundings (push–pull inpainting). The engine draws those stars itself.
4. **Background out:** the 25th percentile of the border is subtracted.
5. **Edges:** an elliptical window: 1 inside the ellipse at 3/4 of the image, falling smoothly to 0 at the ellipse touching its edges.
6. **Brightness:** scaled so the total light equals the integrated `vmag`. The engine draws the cards additively at the stars' photometry, at physical brightness (unlike the dome's hydrogen layer, which it shows 10 times brighter).

The sky dome's hydrogen layer is removed under each card with the same window, so a nebula's glow is not counted twice. Images are cached in `data/raw/nebulae/`.

A galaxy is made of stars, so the Magellanic Clouds are built differently:

1. **Image:** a DSS2 colour mosaic from hips2fits, cut in 2048-pixel tiles on one gnomonic grid, north up. The astrometry is exact, so there is no fit. The Large Cloud's card is 14° and 8192 pixels square, the Small Cloud's 7° and 4096 pixels: both about 6″ per pixel. The DSS plates' edges show as faint steps in places.
2. **Stars out:** only the stars the engine draws as points: the catalogue's, and Gaia's to the sky dome's cut (G 12). Their radius is 2.5 times a nebula's and grows faster with brightness (10^0.25 per magnitude), for the photographic plates' wide halos. Every fainter star stays, as the galaxy's own light.
3. **Background out and edges:** as a nebula's.
4. **Brightness:** the light the sky dome holds for the galaxy: its glow above the Milky Way's level around it (the median over the ring from 1 to 1.25 of the window's radius), under the card's window. The card's total light is set to that (`vmag`). Gaia does not resolve Andromeda's and Triangulum's stars, so the dome holds little of their light; theirs is their total V from RC3 (de Vaucouleurs et al. 1991): 3.44 and 5.72.

The sky stage then lowers the dome's starlight under each galaxy card to that surrounding level, with the same window, so the galaxy's light is drawn once, by its card, and its total brightness is unchanged. Andromeda (4.5°) and Triangulum (1.6°) are built the same way.

Nebulae too large for an observatory photograph are survey mosaics, built like the galaxies' (one gnomonic grid, tiles from hips2fits):

1. **Image:** DSS2 colour for most (the North America, Pelican, Heart, Soul, California, Gamma Cygni and Flame nebulae, the Cygnus Loop, the Rho Ophiuchi clouds). The three largest (Barnard's Loop, the Vela supernova remnant, the Gum Nebula, 10–42°) come from SHASSA's continuum-subtracted hydrogen-alpha (0.8′ resolution, as FITS) and take the hydrogen glow's colour.
2. **Stars out:** DSS: the stars the engine draws as points, with photographic halos as for a galaxy, and every small point standing out of a median filter (so the Milky Way's faint stars are not drawn twice). SHASSA: the residuals of its star subtraction, both bright and dark, the bleed trails of the brightest stars (V < 4.5) along the image's rows, and saturated pixels (above 5 times the 99.5th percentile: bright stars, the Orion Nebula's core).
3. **Smooth floor out:** the plate's sky fog and smooth glow, the 10th percentile in each of 16 × 16 blocks, joined by a bicubic resize, is subtracted, so the card holds the nebula's structure.
4. **Brightness:** a scale fitted (beside a free zero level, which is not drawn) to the dome's hydrogen glow as the engine draws it (10 times its physical brightness) at the dome's resolution, inside the card's window and outside any smaller card on it. The sky stage then takes the card's own light, averaged over each dome texel, out of the dome's hydrogen glow, rather than clearing the glow under the card as for a photograph: the dome keeps the smooth glow and the card adds the fine structure.

Cards overlap: the Pelican lies on the North America Nebula's card, the Horsehead on the Flame's, the Orion Nebula on Barnard's Loop's, the Vela remnant and the Carina Nebula on the Gum Nebula's, the Tarantula on the Large Magellanic Cloud's. The cards are built largest first. A smaller card's window is then cut out of every larger card it lies on, so each part of the sky's light is drawn once, by the sharpest card holding it. A photograph without a catalogued magnitude takes its brightness from the card it lies in, before the cut (the Tarantula, the Horsehead), or, lying in none, from the dome's hydrogen glow as drawn under its window (the Rosette).

### `black_holes.tsv`

Black holes (`sc-pipeline enrich --only blackholes`), one row each, not joined to `stars.scst` (no `index`): the engine appends a dark record for each, and for Gaia's a record for its luminous companion, after the Solar System's bodies.

- **Gaia DR4** (`gaiadr4.bh_two_body_orbit`, `confidence_level` 1): the 26 dormant black holes, with the whole orbit of the luminous star about its dark companion. Distance 1 / (parallax − `tentative_parallax_bias`). `t_peri_jd` = 2457936.875 (J2017.5, DR4's reference epoch) + `t_periastron`.
- **BlackCAT** (Corral-Santana et al. 2016, VizieR J/A+A/587/A61): X-ray transients whose black hole's mass is measured (with errors, or as a range narrower than a factor of 2) and whose distance is known. A mass ratio above 1 is read as M1 / M2.
- **Cygnus X-1** (Miller-Jones et al. 2021) and **Sagittarius A\*** (GRAVITY Collaboration 2022): from the published values.

| column | meaning |
|---|---|
| `id`, `name`, `aliases` | key, display name, other names (comma-separated) |
| `kind` | `dormant` (Gaia), `xray`, `supermassive` |
| `disc` | the accretion flow drawn: `none`, `quiet` (a transient in quiescence), `active` (Cygnus X-1, GRS 1915+105), `faint` (Sgr A\*'s glow) |
| `ra`, `dec`, `l`, `b`, `dist_pc` | position (degrees, parsecs) |
| `x`, `y`, `z` | the barycentre, heliocentric Galactic, parsecs |
| `east_x/y/z`, `north_x/y/z` | the sky's east and north there (unit vectors, Galactic): the frame of an orbit given on the sky |
| `mass`, `mass_lo`, `mass_hi` | the black hole's mass and its range (solar masses) |
| `companion_mass`, `companion_type` | the companion star's mass and spectral type |
| `companion_absmag`, `companion_teff`, `companion_radius_rsun`, `companion_r/g/b` | Gaia's luminous companions: drawn as a star (absolute V, from G and BP − RP dereddened) |
| `period_d`, `ecc`, `incl_deg`, `omega_deg`, `node_deg`, `t_peri_jd` | the orbit. Gaia's: complete (ω the luminous star's argument of periastron). X-ray binaries: period and inclination (the node is not known) |
| `a_au` | the relative orbit's semi-major axis (Kepler's third law from the period and both masses) |
| `disc_outer_au` | the disc's outer edge: 0.7 of the black hole's Roche lobe (Eggleton 1983) |
| `gaia_dr4`, `ref`, `notes` | Gaia DR4 source id, references, a sentence for the panel |

The engine draws only the inner 1,000 Schwarzschild radii of a disc (beyond, it is too cool to see), and the lensing with it (`render/BlackHoleLens`, `shaders/metal/Lens.metal`).

### `gaia_stars.scst`

Gaia DR3's stars brighter than G = 12 that the catalogue lacks (about 3 million), in the `stars.scst` format (version 1, the same 20-byte records, ascending absolute magnitude). The engine draws them as points, like the catalogue's stars, but they are not part of the catalogue: no per-record files go with them, and they are never picked or labelled. With the sky dome holding only the light of fainter stars, the Milky Way is made of them.

- **Duplicates:** a source that is a catalogue star is dropped, by its Gaia DR3 id (SIMBAD's cross-identifier in `stars.simbad.tsv`), or else by position (within 10″, with G within 1.5 mag of the star's V) for the catalogue stars SIMBAD gave no Gaia id.
- **Distance:** Bailer-Jones et al. (2021): the photogeometric distance, else the geometric one, else 1 / parallax when it is good to 20 %. A source with none of these (about 1 %) is placed at the median distance of the sources of its magnitude, and flagged `1` (in this file: *distance estimated*), so its light is still there.
- **Brightness:** V from G and BP − RP (Riello et al. 2021), as the catalogue's; the absolute magnitude from the distance, without extinction (as seen).
- **Colour:** a blackbody at the Teff from BP − RP (Mucciarelli & Bellazzini 2020), reddened as seen.

The query runs in 48 pieces (source_id ranges, one per HEALPix level-1 pixel) and joins `external.gaiaedr3_distance`. It is cached in `data/raw/gaia_stars/`.

### `sky_dome.scsk` (version 2, little-endian)

The diffuse light behind the stars, as a Galactic longitude–latitude map:

- **RGB, the faint stars:** the unresolved light of the stars the catalogue does not hold: every Gaia DR3 source with G at or above the cut, summed in bins of 0.2°. The cut is 12 when `gaia_stars.scst` holds the brighter stars as points, else 9 (the catalogue is nearly complete to about V = 9). The Milky Way band, the bulge, the dust lanes (fewer stars behind dust), the Magellanic Clouds and M31's core all come from star counts, and nothing is counted twice. Under the Magellanic Clouds' cards the starlight is lowered to the Milky Way's level around them (above), since the cards draw the Clouds.
- **A, glowing hydrogen:** Finkbeiner's (2003) composite all-sky H-alpha map (WHAM, VTSS and SHASSA, stars removed, 6′ resolution), in the same brightness units. Its colour is in the header.

The engine draws it behind the stars, at the stars' photometry.

The header is 48 bytes: magic `"SCSK"`, u16 version = 2, u16 header size = 48, u32 width, u32 height, f32 `mag_zero`, f32 `mag_min`, f32 × 3 `emission_rgb`, then 12 reserved bytes. (Version 1 had a 32-byte header that ended after `mag_min`, and no hydrogen layer.)

| Field | Meaning |
|---|---|
| `width`, `height` | texels (1800 × 900 for 0.2° bins) |
| `mag_zero` | surface brightness, V mag/arcsec², of a texel value of 1 (20) |
| `mag_min` | the Gaia G cut: only sources this faint or fainter are summed |
| `emission_rgb` | the hydrogen glow's colour, linear sRGB with the brightest channel 1: H-alpha plus H-beta at the recombination ratio (1 : 1/2.86 in energy), through the CIE 1931 colour-matching functions |

Then `width × height` texels of 4 half floats (RGBA, 8 bytes), row by row. Row 0 is the southernmost (b from −90°), column 0 starts at l = 0°, increasing with l; texel centres are at (i + ½) and (j + ½) bin widths.

- **RGB** is linear sRGB: the colour of a blackbody at the bin's temperature (from its summed BP − RP, Mucciarelli & Bellazzini 2020), with the brightest channel equal to 10^(−0.4 (S_V − mag_zero)), where S_V is the bin's V surface brightness (G converted with Riello et al. 2021's G − V). Lightly smoothed (Gaussian, σ = 0.8 bins).
- **A** is the hydrogen glow in the same units, 10^(−0.4 (S − mag_zero)), with S its V-equivalent surface brightness: the illuminance of its H-alpha and H-beta (683 lm/W times the eye's response) over that of a V = 0 star (2.54 × 10⁻⁶ lux). One Rayleigh is about 31.7 mag/arcsec², so only the brightest regions (thousands of Rayleighs, about 22 mag/arcsec²) approach the Milky Way's glow, as to the eye. The engine shows it 10 times brighter than that, more like a long exposure, and draws the whole dome at its real colour (saturation 1). Each texel is the mean of 3 × 3 samples of the map.

The Gaia query runs in 48 pieces (source_id ranges, one per HEALPix level-1 pixel; a piece the archive is slow on is split in four), cached in `data/raw/gaia_sky/`. The H-alpha map (`lambda_halpha_fwhm06_0512.fits`, from NASA LAMBDA) is cached in `data/raw/halpha/`.

## `star_tree/` (version 1, little-endian)

Gaia DR4's sources from G = 12 down (1,996,980,945 of its 2,000,033,276; brighter ones are the catalogue's and `gaia_stars.scst`'s), built by `sc-pipeline star-tree` into an octree around the Sun. Each node holds the **brightest** 32,768 stars of its cube (by absolute magnitude) and hands the rest to its eight children, so the stars a view can show sit near the top; a node too faint to open is drawn as the light it stores for its whole subtree.

**`nodes.bin`:** an 8,192-byte header, then the nodes (root first; a node's index is its position).

| Header field | Type | |
|---|---|---|
| magic | 4 bytes | `SCTR` |
| version | uint16 | 1 |
| header_bytes | uint16 | 8192 |
| node_count | uint32 | |
| point_count | uint64 | |
| root_half | float64 | pc: the root cube is ±131,072 pc around the Sun |
| node_capacity | uint32 | 32,768 |
| m_zero, m_step | float32 ×2 | absolute V = m_zero + code × m_step (−10, 0.125) |
| mag_min | float32 | 12: the tree holds sources from this G down |
| node_bytes | uint32 | 160 |
| colour table | float32 ×256×4 | linear RGB (brightest channel 1, fourth unused) per colour code |

| Node field | Type | |
|---|---|---|
| center | float64 ×3 | pc, Galactic frame |
| half | float64 | half the cube's edge, pc |
| first | uint64 | index of its first point in `points.bin` |
| count | uint32 | its own points (≤ 32,768) |
| depth | uint8 | root 0 (+3 bytes padding) |
| child | int32 ×8 | node index per octant (bit 0: +x, bit 1: +y, bit 2: +z), −1 none |
| m_bright, m_faint | float32 | brightest and faintest absolute V of its own points |
| m_bright_below | float32 | brightest absolute V in its children's subtrees (+∞ if none) |
| own_*, all_* | 8 × float32 each | its own points' and its whole subtree's light: `lum` (Σ 10^(−0.4 M)), `r g b` (light-weighted colour), `cx cy cz` (light-weighted centroid, pc), `rad` (light-weighted RMS distance from it, pc); then 4 bytes padding |

**`points.bin`:** 8 bytes a star, node by node (each node's `count` points from `first`), sorted brightest first within a node (by `m` code, ascending), so the stars a view can show as points are a prefix of a node's points.

| Field | Type | |
|---|---|---|
| x, y, z | uint16 ×3 | position in the node's cube: center − half + (q + 0.5) / 65536 × 2 half |
| m | uint8 | absolute V code (see the header; as seen, without extinction) |
| c | uint8 | colour code: BP − RP = −0.5 + code / 51; 255 unknown (drawn as BP − RP 1) |

**`light.bin`:** each node's light grid: its whole subtree's light binned into 8 × 8 × 8 cells of its cube, so a node too far to open can be drawn as soft blobs that keep the shape of its light (dust lanes, star clouds) rather than as one blob. Only non-empty cells are stored. A 64-byte header, then per node (in node order) its range of cells, then the cells.

| Header field | Type | |
|---|---|---|
| magic | 4 bytes | `SCTL` |
| version | uint16 | 1 |
| header_bytes | uint16 | 64 |
| node_count | uint32 | as `nodes.bin` |
| grid | uint32 | 8: cells per axis |
| cell_count | uint32 | all nodes' cells |

| Per node | Type | |
|---|---|---|
| first, count | uint32 ×2 | its cells: `count` from index `first` |

| Cell field | Type | |
|---|---|---|
| cell | uint16 | ix + grid (iy + grid iz), ix along +x from the cube's low corner |
| lum | float16 | its fraction of the subtree's light (`all_lum`; a node's fractions sum to 1) |
| r, g, b | uint8 ×3 | light-weighted colour, linear, brightest channel 255 (+1 byte padding) |

About 94 M cells (750 MB) for the DR4 tree; a node's grid sums its own points and its children's grids, so the whole file is built in one pass from the leaves up (about a minute).

- **Distance** (each source keeps its exact direction):
  - 1 / parallax where the parallax is good to 20 % (255 M);
  - else DR4's photometric distance, `distance_gspphot` (742 M);
  - else a draw from a prior (968 M): the density of distances of stars of the same G (1-mag bins) in the same direction (HEALPix level 4, coarser where the sample is thin), estimated from a random 2.4 M-source sample of DR3 with Bailer-Jones et al. (2021) distances, multiplied by the source's own parallax likelihood. The draw is fixed by the source_id, so a rebuild puts every star in the same place.
  - In the Magellanic Clouds' fields (LMC 9°, SMC 5° radius), sources the astrometry does not rule out (a parallax or proper motion inconsistent with membership; below G = 20 only a good parallax) are placed at the Cloud's distance (49.59 kpc, Pietrzyński et al. 2019; 62.44 kpc, Graczyk et al. 2020) with a Gaussian depth spread of 1 and 3 kpc (33 M). The prior leaves out its sample's stars in those fields.
- **Brightness and colour:** as `gaia_stars.scst` (V from G and BP − RP; colour from BP − RP).
- **Build:** DR4's `GaiaSource` (2,813 Parquet files, 581 GB) is read over HTTP range requests, only the ten columns needed (about 116 GB), into `data/raw/gaia_dr4/columns/` (63 GB, zstd). Per-source records go to `data/raw/gaia_dr4/stage1/` (36 GB); nodes too large for memory are split on disk. All three can be deleted once the tree is built; a rerun downloads again. About 16 minutes for the records, 73 for the tree and 1 for the light grids on 8 cores, plus the download.

## Planned (not yet implemented)

- Merged builds: Gaia stars plus Hipparcos bright stars, deduplicated with a cross-match.
