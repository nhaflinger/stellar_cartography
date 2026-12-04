# Stellar Cartography

A real-time, wall-projected 3D star map in the spirit of the stellar cartography room from *Star Trek Generations*, built on real astrometric catalogs.

The project has two parts:
- **`pipeline/`** (Python): fetches star catalogs and turns them into engine-ready data. Hipparcos/HYG works now; Gaia DR4 is next.
- **Engine** (C++, planned): Metal first, with an abstract backend so Vulkan/CUDA can be added. It will include its own multi-projector display layer (per-projector views, warping, edge blending, sync) in place of Unreal's nDisplay.

## Pipeline quick start

```sh
cd pipeline
uv sync
uv run sc-pipeline build hyg41          # downloads HYG v4.1, builds data/build/hyg41/
uv run sc-pipeline enrich                # adds SIMBAD, exoplanet and double-star metadata to it
uv run sc-pipeline info ../data/build/hyg41
uv run pytest
```

`enrich` cross-matches every star against several archives and writes `stars.simbad.tsv`, `planets.tsv` and `doubles.tsv` into the build. It also writes the Solar System (`solar_system.tsv` and image maps in `textures/`) (see [docs/data-format.md](docs/data-format.md)):

- **SIMBAD:** names, object type, spectral type, radial velocity, published Teff/log g/[Fe/H], and identifiers including Gaia DR3 and TESS ids.
- **NASA Exoplanet Archive and exoplanet.eu:** every confirmed exoplanet and TESS candidate, matched to its host star where the host is in the build.
- **Washington Double Star Catalog:** the pairs in each multiple system, with orbits from the Sixth Orbit Catalog.
- **The Solar System:** the 8 planets, the 5 dwarf planets, 7 other large minor bodies and the 22 largest moons, with orbital elements, physical data, rotation models and image maps. Moon orbits are refitted to JPL Horizons. `engine/tools/ephem_check.py` compares the engine's positions with Horizons.

Options:

- `--only simbad,planets,doubles,solar` runs some stages only. SIMBAD runs first, because the other stages match through its identifiers.
- `--no-eu` skips exoplanet.eu, whose export takes several minutes to stream.
- `--refetch` downloads everything again.

The CDS services have mirrors: when Strasbourg is down, the Harvard (CfA) mirrors are used automatically.

## Engine quick start (macOS)

```sh
cd engine
cmake -S . -B build -G Ninja && cmake --build build
./build/stellar                      # loads data/build/hyg41/stars.scst
./build/stellar --help               # options; press H in the window for controls
```

Selecting a star (click, or `/` to search) shows its details on the right: SIMBAD's identifiers, spectroscopy, radial velocity and HR position. When the enrichment files are in the build, a system panel on the left shows the star's companions and planets, with an orbit diagram and the habitable zone. The Sun's own planets are built in.

C or a double-click travels to the selected star. There are two travel styles, and T switches between them:

- **reticle** (the default): it works in two stages. First a circular sight locks onto the star's system, or onto the region around a lone star, and the view dives straight in until the system fills the screen. Then a telescopic sight locks onto the star and the view dives in again. Each dive holds the view still while closing in, so it reads as a zoom.
- **route**: the course is plotted as a ribbon, then the camera flies it like a ship, swinging past a companion on the way in.

`--travel route` starts in route mode, and `--fly STAR` travels on launch.

Close up, a star's surface follows its physics. Cool stars show granulation sized by their surface gravity, from fine granules on the Sun to a few giant cells on Betelgeuse. Hot stars are smooth. Sunspots come and go on the calendar, following the star's activity cycle; the Sun follows its real 11-year cycle. `--date YYYY-MM-DD` shows the surfaces as they would look on another day. Above the limb, cool stars have a red chromosphere, looped prominences and a faint corona.

The Sun's planets, dwarf planets, minor bodies and moons sit at their real positions for the date and move in real time. They can be searched, selected and travelled to like stars, and the camera then rides along with the body. Close up they are lit spheres with their image maps (real mission mosaics). The dwarf planets beyond Neptune, which no spacecraft has visited, have illustrative surfaces made from Pluto's and Triton's terrain, labelled as such. The rest are shown in their mean colour, and Haumea is an ellipsoid. Earth has city lights and clouds, Saturn has its rings with shadows, and thin atmospheres show at the limb. Bodies shine by reflected light and do not glow.

GPU timing: `SC_FRAME_LOG=1` prints each frame's GPU time (`gpu_ms`). `engine/tools/gpu_profile.py -- --view sun --frames 1000` records an Instruments Metal System Trace and prints the GPU time of each render pass. Add `--binary` to profile another build. It needs Xcode. Apple GPUs change clock speed with load, so compare builds over alternating runs rather than single runs.

Layout: `src/rhi/` holds the GPU abstraction (Metal backend in `rhi/metal/`). `src/platform/` holds the window and input (Cocoa in `platform/macos/`). `src/render/` holds the camera and star renderer, and `shaders/` holds the Metal shaders. Only `rhi/metal/` and `platform/macos/` are macOS-specific.

Data goes under `data/`. Set `SC_DATA_DIR` to put it somewhere else, such as an external drive. The output format is specified in [docs/data-format.md](docs/data-format.md).

## Data credits

- HYG Database v4.1, astronexus (David Nash), [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). It is derived from Hipparcos, the Yale Bright Star Catalog and the Gliese Catalog of Nearby Stars. Builds derived from it carry the same licence.
- Enrichment data (`sc-pipeline enrich`):
  - This research has made use of the SIMBAD database, operated at CDS, Strasbourg, France (Wenger et al. 2000, A&AS 143, 9).
  - This research has made use of the NASA Exoplanet Archive, which is operated by the California Institute of Technology under contract with the National Aeronautics and Space Administration under the Exoplanet Exploration Program. It includes TESS Project Candidates.
  - The Extrasolar Planets Encyclopaedia, [exoplanet.eu](https://exoplanet.eu) (Schneider et al. 2011, A&A 532, A79).
  - The Washington Double Star Catalog and the Sixth Catalog of Orbits of Visual Binary Stars, maintained at the U.S. Naval Observatory (Mason et al. 2001, AJ 122, 3466).
- Solar System (`sc-pipeline enrich`): ephemerides and physical data from NASA/JPL Solar System Dynamics (approximate planetary positions, satellite mean elements, the Small-Body Database and Horizons); rotation models from the IAU WGCCRE (Archinal et al. 2018). Planet image maps by [Solar System Scope](https://www.solarsystemscope.com/textures/), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), based on NASA data. Moon, dwarf planet and asteroid maps from the [USGS Astrogeology Science Center](https://astrogeology.usgs.gov/) and NASA/JPL mission mosaics (Voyager, Galileo, Cassini, New Horizons, Dawn, Viking; public domain). Haumea's shape and pole from Ortiz et al. 2017 (Nature 550, 219).
- Gaia data (planned): ESA mission *Gaia*, processed by the Gaia DPAC.
