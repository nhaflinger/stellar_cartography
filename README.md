# Stellar Cartography

A real-time 3D star map in the spirit of the stellar cartography room from *Star Trek Generations*, built on real astrometric catalogs.

The project has three parts:
- **`pipeline/`** (Python): fetches star catalogs and turns them into engine-ready data. Hipparcos/HYG and Gaia DR3 work now; Gaia DR4's two billion stars are built into a star tree that the engine will stream.
- **Engine** (C++): runs on macOS (Metal) and Linux (Vulkan), behind one abstract GPU backend.
- **`room/`** (Python): scans a room with one projector and one camera, so the engine can be projected onto its walls (in the manner of Microsoft's RoomAlive). Scanning, calibration and the correction for a viewer work on synthetic captures; the real capture and the engine's side come next.

## Pipeline quick start

```sh
cd pipeline
uv sync
uv run sc-pipeline build hyg41          # downloads HYG v4.1, builds data/build/hyg41/
uv run sc-pipeline enrich                # adds SIMBAD, exoplanet and double-star metadata to it
uv run sc-pipeline star-tree             # optional: Gaia DR4's two billion stars (116 GB download, about 1.5 h)
uv run sc-pipeline info ../data/build/hyg41
uv run pytest
```

`enrich` cross-matches every star against several archives and writes `stars.simbad.tsv`, `planets.tsv` and `doubles.tsv` into the build. It also writes the sky dome (`sky_dome.scsk`), the sky's nebulae and galaxies as image cards (`nebulae.tsv`), the black holes (`black_holes.tsv`) and the Solar System (`solar_system.tsv`, image maps in `textures/` and shape models in `shapes/`) (see [docs/data-format.md](docs/data-format.md)):

- **SIMBAD:** names, object type, spectral type, radial velocity, published Teff/log g/[Fe/H], and identifiers including Gaia DR3 and TESS ids.
- **NASA Exoplanet Archive and exoplanet.eu:** every confirmed exoplanet and TESS candidate, matched to its host star where the host is in the build, and classed by size and temperature (super-Earth, mini-Neptune, lava world, hot Jupiter, ...). Each kind gets an illustrative map (`exoplanet_styles.tsv`, `textures/exo_*.jpg`), mixed from Solar System terrain and cloud bands.
- **Washington Double Star Catalog:** the pairs in each multiple system, with orbits from the Sixth Orbit Catalog.
- **Gaia DR3 (stars as points):** the roughly 3 million Gaia stars brighter than G = 12 that the catalogue lacks (`gaia_stars.scst`), with Bailer-Jones distances, drawn as points at the same brightness as the catalogue's own (not selectable). `K` cycles them on, tinted green (to tell them from the catalogue's), and off; `SC_GAIA=0` starts with them hidden.
- **Gaia DR3 (sky dome):** the light of every Gaia star fainter than those drawn as points (G ≥ 12), summed into a Galactic map (`sky_dome.scsk`). The engine draws it behind the stars at their own photometry: the Milky Way's glow, its dust lanes and the Magellanic Clouds, from star counts. Finkbeiner's all-sky H-alpha map adds the emission nebulae's glow. `M` cycles its look: photographic (the default: brighter, stars included, with a contrast stretch that deepens the dust lanes, as in a long exposure; `SC_SKY_PHOTO=gain,contrast,ref` tunes it), as the eye sees it (true brightness), and off.
- **Gaia DR4 (star tree, `sc-pipeline star-tree`):** Gaia DR4's stars from G = 12 down, 1,996,980,945 of them, as a brightest-first octree around the Sun (`star_tree/`, 16 GB). Distances from good parallaxes, else DR4's photometric distances, else a draw from a Galactic prior built from Bailer-Jones distances; stars in the Magellanic Clouds are placed at the Clouds' distances. Each node also stores an 8³ grid of its subtree's light (`light.bin`). The engine streams it when run with `SC_TREE=1` (experimental): the nodes a view needs are opened brightest first within a 16 M-point budget, their faint stars become the Milky Way's glow, and the subtrees left closed are drawn from their light grids.
- **Nebulae (ESO and NOIRLab images):** thirteen nebulae (Orion, Lagoon, Helix, Ring, Dumbbell, Crab, Carina, Tarantula, Eagle, Omega, Trifid, Rosette, Horsehead) as observatory photographs, refitted to Gaia astrometry, with their foreground stars removed. Each is placed at its distance and real size, facing the Sun, at its real brightness (`nebulae.tsv`, `textures/neb_*.png`). From near Earth they are exactly right. They fade out as the view turns away from Earth's line of sight. Each image's credit shows beneath it when it is large on screen. They are found with `/`, and travelled to along Earth's line of sight (below). `N` turns them on and off.
- **Black holes:** Gaia DR4's 26 dormant black holes (dark companions of ordinary stars, found by their stars' wobble), the black holes in X-ray binaries with measured masses (BlackCAT, and Cygnus X-1) and Sagittarius A\* (`black_holes.tsv`). Each is named wherever it is in view, can be picked, selected and travelled to, and has its own panel (mass, horizon size, companion, orbit, how it was found). A Gaia black hole's star is drawn on its orbit about their barycentre, on the date. Close up, the black hole bends the light around it (below): a dormant one is seen only by that; an X-ray binary has an accretion disc in its orbital plane, bright for the persistent sources (Cygnus X-1, GRS 1915+105) and dim and red for the transients between outbursts; Sagittarius A\* has a faint glow.
- **Large nebulae (DSS2 and SHASSA):** nebulae too large for one photograph as survey mosaics: North America, Pelican, Heart, Soul, California, Gamma Cygni, Flame, the Cygnus Loop and the Rho Ophiuchi clouds from the Digitized Sky Survey's colour images; Barnard's Loop, the Lambda Orionis ring, the Vela supernova remnant and the Gum Nebula from the Southern H-Alpha Sky Survey, in hydrogen's colour. Their brightness is fitted to the sky dome's hydrogen glow, which the dome then leaves to the cards. Two dark clouds, the Coalsack and the Pipe Nebula, are named and placed without an image.
- **Galaxies (DSS2):** the Magellanic Clouds, Andromeda (M31) and Triangulum (M33) as image cards like the nebulae, at their distances (50 and 62 kpc, 761 and 840 kpc) and real size, from the Digitized Sky Survey's colour images. The stars drawn as points are taken out of the images. The Clouds' brightness is the light the sky dome held for them, which the dome then leaves to the cards; Gaia does not resolve Andromeda's and Triangulum's stars, so theirs is their catalogued total (V 3.44 and 5.72). They are far beyond travel, so C or a double-click points the scope at them, to magnify into them.
- Every card can be selected and found with `/`; a smaller card lying on a larger one (the Tarantula in the Large Magellanic Cloud, the Pelican in the North America card's field) is cut out of the larger card's image.
- **The Solar System:** 106 bodies, with orbital elements, physical data, rotation models, image maps and shape models:
  - the 8 planets and the 5 dwarf planets;
  - other large and notable small bodies, each with its dynamical category: asteroids visited by spacecraft or imaged by radar, Lucy's trojans, centaurs, comets, Arrokoth, the interstellar objects;
  - the 22 largest moons and notable small ones (Saturn's ring moons, co-orbitals and trojans, Pluto's small moons and others), and moons of small bodies.

  Moon orbits are refitted to JPL Horizons, with the librations of resonant moons. 41 irregular bodies have real shape models. `engine/tools/ephem_check.py` compares the engine's positions with Horizons.

Options:

- `--only simbad,planets,doubles,solar` runs some stages only. SIMBAD runs first, because the other stages match through its identifiers.
- `--no-eu` skips exoplanet.eu, whose export takes several minutes to stream.
- `--refetch` downloads everything again.

The CDS services have mirrors: when Strasbourg is down, the Harvard (CfA) mirrors are used automatically.

## Projection room (`room/`)

```sh
cd room
uv sync
uv run sc-room demo      # simulate, calibrate, scan, check and preview, in ../data/room/synthetic (about 6 min, 1.3 GB)
uv run pytest
```

The rig is a projector and a camera fixed to one bar (about 25 cm apart). The projector shows Gray-code patterns (each projector column and row numbered in binary, one bit per pattern, each with its inverse), then sinusoidal stripes 16 pixels apart in 8 shifted steps (phase shifting). The Gray codes tell, for every camera pixel, which projector pixel lit it; the stripes' phase tells where within that pixel, to about a tenth of a pixel. Eight steps make the phase indifferent to the projector's gamma. The frames are `white`, `black`, `colNN`/`colNNi`, `rowNN`/`rowNNi` (Gray bits) and `col_p16_K`/`row_p16_K` (stripes, period and step in the name); without the stripes, the scan falls back to averaging the Gray codes over a small window.

- **Calibration** (once per rig, `sc-room calibrate`): a ChArUco board (a chessboard with ArUco markers, printed on a rigid board) held in about twenty poses in front of the rig, each scanned with the full pattern sequence. The camera finds the board's corners; a homography fitted to the decoded pixels around each corner carries it into the projector's image (Moreno & Taubin 2012). OpenCV then calibrates both lenses and the pair's relative pose.
- **Scan** (`sc-room scan`): the room under the same patterns. Each camera pixel's ray is intersected with its projector pixel's ray; points off their neighbours' depth are dropped. The result is one 3D point per projector pixel (`projector_map.npy`, in the camera's frame, metres), what the projection needs, resampled by a Gaussian-weighted mean (as wide as the samples' spacing, so a camera with fewer pixels than the projector still fills it) that fills the gaps between samples and leaves depth edges out. Also `projector_response.npy`, how bright each projector pixel's light looks where it lands, and `room.ply`, a mesh for viewing.
- **Correction** (`warp.py`): the projector frame that looks right from a viewer's eye. Each projector pixel's 3D point, seen from the eye, falls in some direction; the intended picture's pixel in that direction is what the projector pixel shows. The engine will do this on the GPU every frame; `sc-room preview` shows it in the simulator: a test card seen by a viewer in the room, projected as it is and corrected (`preview/side_by_side.png`). The correction is right from that one eye point. Brightness is evened out too (`warp.brightness_gain`): parts of the room that catch the light at a shallow angle, lie farther or are darker look dimmer, and a projector can only dim, so the rest is dimmed to match the dimmest tenth: the picture is even and keeps about 61 % of its light (matching the dimmest quarter instead keeps 78 %, leaving the parts lit at a shallow angle a little dim). The preview scales each view to the uncorrected one's highlights, as the eye adapts in a dark room, so the dimmed picture looks about as bright. `preview/brightness.png` compares no correction, the default and the dimmest quarter left dim. It assumes a linear projector, whose real response is still to be measured.
- **Simulator** (`sc-room simulate`): a virtual living room (5 × 4 × 2.6 m, some furniture), a 1080p projector (throw ratio 1.3, the usual offset lens) and a wide webcam (85°, barrel distortion), on the same bar. It renders what the camera would capture: albedo times the room's light plus the projector's (inverse square, angle of incidence, shadows), projector focus blur and black level, the sensor's blur, photon and read noise, 2 × 2 samples per pixel, 8-bit. It writes the captures in the layout the real rig will (`captures/rig.json`, `captures/room/`, `captures/board_NN/`, one PNG per pattern) and the true answers (`truth/`). `sc-room evaluate` compares.

On the default synthetic rig (1080p camera, 20 board poses): lenses within 0.1 % in focal length, the projector's position relative to the camera within 0.5 mm and 0.04°, and the room (3 to 5.5 m away) within 4.8 mm (median), 11 mm for 95 % of the projector's pixels, 99.8 % of which are mapped. At 4 m a projector pixel spans about 2.5 cm of depth for a 25 cm baseline. With the true calibration the scan alone is within 1.5 mm, so the calibration now sets the precision: more board poses, and tilted ones, are what improve it.

With a 4K projector (`--projector 3840x2160`): a 4K camera (`--camera 3840x2160`) gives the room within 1.9 mm (median), 4.4 mm for 95 % of pixels, and the pair's rotation within 0.006°; a 1080p camera still maps 99.8 % of the projector's pixels, within 7.7 mm, as its pixels span several of the projector's. The 4K simulation needs about 25 minutes of CPU, 4 GB of memory and 5.7 GB of disk.

## Engine quick start (macOS)

```sh
cd engine
cmake -S . -B build -G Ninja && cmake --build build
./build/stellar                      # loads data/build/hyg41/stars.scst
./build/stellar --help               # options; press H in the window for controls
```

## Engine quick start (Linux)

The same engine, drawn with Vulkan in an X11 window (GLFW), with GTK3 help and find windows. It needs a Vulkan 1.3 GPU with push descriptors and robustness2 (any recent NVIDIA, AMD or Intel driver). On Ubuntu 22.04:

```sh
sudo apt install cmake ninja-build g++ libvulkan-dev glslang-tools vulkan-validationlayers \
                 libglfw3-dev libgtk-3-dev libfreetype-dev libfontconfig-dev libpng-dev libjpeg-dev
cd engine
cmake -S . -B build -G Ninja && cmake --build build
./build/stellar
```

The Vulkan shaders in `shaders/vulkan/` are GLSL ports of the Metal shaders in `shaders/metal/`, one file per entry point; a change to a `.metal` shader needs the same change there. `SC_VK_VALIDATION=1` turns on the Vulkan validation layer, and `SC_GPU=name` picks a GPU by name. Screenshots go to `~/Pictures/Stellar Cartography`. Movie recording (R) is not available on Linux yet.

On a display at 1 pixel per point the bloom starts at full resolution, so glows are as wide on screen as at a Retina Mac's 2 pixels per point (`src/render/Bloom.cpp`).

Selecting a star (click, or `/` to search) shows its details on the right: SIMBAD's identifiers, spectroscopy, radial velocity and HR position. When the enrichment files are in the build, a system panel on the left shows the star's companions and planets, with an orbit diagram and the habitable zone. The Sun's own planets are built in.

C or a double-click travels to the selected star. There are two travel styles, and T switches between them:

- **reticle** (the default): it works in two stages. First a circular sight locks onto the star's system, or onto the region around a lone star, and the view dives straight in until the system fills the screen. Then a telescopic sight locks onto the star and the view dives in again. Each dive holds the view still while closing in, so it reads as a zoom.
- **route**: the course is plotted as a ribbon, then the camera flies it like a ship, swinging past a companion on the way in.

`--travel route` starts in route mode, and `--fly STAR` travels on launch.

O puts up the scope, which magnifies the sky from where the camera is, up to 2,500× (a field about 1.4′ high, near the Hubble and Webb telescopes' resolution). The camera stays put: dragging looks around, scrolling magnifies, and O or Esc takes it down. Magnifying keeps surface brightness, as an eyepiece does: a nebula grows but does not brighten, and stars stay points. Past a nebula image's own resolution, the scope says so. `--magnify N` (testing, with `--keys o@2`) sets the magnification.

A nebula is a photograph, right only along Earth's line of sight. Selecting one (click it, or find it with `/`) and pressing C, or double-clicking it, travels there along that line: the approach swings onto it on the way in and stops where the nebula fills the view. The view is then held on the line: orbiting and panning are off, and scrolling or W / S moves closer or farther (from a quarter of the arrival distance back out to Earth), with the foreground stars drifting past in true parallax. While held, the nebula is stretched as its photograph was: its brightest part comes out near white, and the other nebulae and the Milky Way's hydrogen glow brighten by the same factor (the HUD shows it, e.g. ×40), easing back once the camera is freed. The stars keep their exposure, and auto-gain rests while the view is held. Where a nebula's image is bright it also hides most of the Milky Way glow behind it (stars stay visible), for contrast as in its photograph; that is not physical, since glowing gas is mostly clear, and `SC_NEBULA_OCCLUSION=0..1` sets how much (0.85 by default). Esc, a preset view (1–4), the scope or travelling elsewhere frees the camera. `--fly NEBULA` travels there on launch.

Close up, a star's surface follows its physics. Cool stars show granulation sized by their surface gravity, from fine granules on the Sun to a few giant cells on Betelgeuse. Hot stars are smooth. Sunspots come and go on the calendar, following the star's activity cycle; the Sun follows its real 11-year cycle. `--date YYYY-MM-DD` shows the surfaces as they would look on another day. Above the limb, cool stars have a red chromosphere, looped prominences and a faint corona.

The Sun's planets, dwarf planets, minor bodies and moons sit at their real positions for the date and move in real time. They can be searched, selected and travelled to like stars, and the camera then rides along with the body. Close up they are lit spheres with their image maps (real mission mosaics). The dwarf planets beyond Neptune, which no spacecraft has visited, have illustrative surfaces made from Pluto's and Triton's terrain, labelled as such. The rest are shown in their mean colour. Haumea and the smallest moons are ellipsoids, and the 41 bodies with shape models (visited asteroids and comets, small irregular moons) are drawn as their real meshes once close, loaded in the background. Their panels give the orbit category (Jupiter trojan, plutino, co-orbital moon, ...) and note approximate or chaotic rotations. Resonant moons librate, and interstellar objects follow hyperbolic orbits. Earth has city lights and clouds, Saturn has its rings with shadows, and thin atmospheres show at the limb. Bodies shine by reflected light and do not glow.

Exoplanets are drawn around their stars the same way once the camera is near the star (about 10,000 AU), and can be searched, selected and travelled to. Their sizes, orbit sizes, eccentricities and periods are real, and transiting planets' orbits are seen edge-on from Earth. Where each planet is on its orbit and how the orbit is turned around our line of sight are not known, so they are fixed illustrative choices; the planets then move at their real periods. Their surfaces are illustrative maps for their kind of world (lava world, temperate super-Earth, ice giant, hot Jupiter, ...), labelled as such in the panel.

Screenshots and movies: P saves a screenshot, with a shutter click, to `~/Pictures/Stellar Cartography/`. On macOS, R starts and stops a movie, saved to `~/Movies/Stellar Cartography/` as HEVC (`.mov`) at the window's full resolution and up to 60 frames a second, in real time; a blinking REC timer shows while it records. The movie shows the sky with its names, credits, grid and reticle, but not the panels, selection brackets or status bar; Shift+R records one with them too (only the REC timer is left out). Frames are copied on the GPU into the encoder's buffers and encoded by the hardware (about 0.4 ms a frame); a movie stops if the window changes size. `--screenshot FILE.png` still writes where it is told.

GPU timing: `SC_FRAME_LOG=1` prints each frame's GPU time (`gpu_ms`) on both platforms. On macOS, `engine/tools/gpu_profile.py -- --view sun --frames 1000` records an Instruments Metal System Trace and prints the GPU time of each render pass. Add `--binary` to profile another build. It needs Xcode. Apple GPUs change clock speed with load, so compare builds over alternating runs rather than single runs.

Layout: `src/rhi/` holds the GPU abstraction (Metal backend in `rhi/metal/`, Vulkan in `rhi/vulkan/`). `src/platform/` holds the window and input (Cocoa in `platform/macos/`, GLFW and GTK in `platform/linux/`). `src/render/` holds the camera and star renderer, and `shaders/` holds the shaders: Metal in `shaders/metal/`, their Vulkan ports in `shaders/vulkan/`, and `ShaderShared.h`, the structs both share with the C++. Those directories hold all the platform-specific code.

Data goes under `data/`. Set `SC_DATA_DIR` to put it somewhere else, such as an external drive. The output format is specified in [docs/data-format.md](docs/data-format.md).

## Rendering strategy

The engine draws only the stars a view can resolve, and everything else as summed light, within a fixed point budget. The bar is 60 fps; the GPU is limited by how many points (vertices) it processes, not by pixel fill, so the budgets count points.

- **Star tree:** Gaia DR4's two billion stars are a brightest-first octree around the Sun (`star_tree/`). The root cube is 262 kpc across; each node keeps the 32,768 most luminous stars of its cube, stored brightest first, and hands the rest to its eight children (205,702 nodes, 17 levels at most). Nodes split where stars are dense, so they are small near the Sun and in the disc, and large in the halo.
- **Streaming:** each view opens the nodes it needs, brightest first, within about 16 million points. Bright stars are drawn as points; faint ones are summed into a glow layer, the Milky Way's unresolved light, drawn from a sample of about 2 million points (every Nth star, carrying N stars' light).
- **Light grids:** every node also stores its whole subtree's light in 8 × 8 × 8 cells of its cube (`light.bin`). A node left closed is drawn as one soft point per cell, so distant regions keep their dust lanes and star clouds.
- **Layers:** the Gaia DR3 points (G < 12) fade into the glow as the camera moves out; the sky dome behind holds the light of fainter stars and the hydrogen glow; image cards hold the nebulae and galaxies, and the dome leaves out what they hold, so no light is drawn twice.
- **Exposure:** without the tree, auto-gain (X) brightens the catalogue's stars as the camera pulls back, by at most 2.5 magnitudes; Gaia's G < 12 points are left at their true brightness, as millions of lifted stars wash the zoomed-out views (2, 3) out to white in the bloom. The tree gives the right brightness at every distance, so auto-gain starts off when it is loaded. A view held on a nebula stretches only the nebulae and the hydrogen glow, not the stars.

- **Black holes:** one full-screen pass after the scene, for the black hole that bends the view most, while it bends some pixel by more than a twentieth of a pixel (`render/BlackHoleLens`, `shaders/metal/Lens.metal`). Rays passing more than 30 Schwarzschild radii out get the weak-field bend (to second order) at their closest approach; closer ones are traced through the Schwarzschild metric (the photon orbit equation, RK4 in steps of the orbit angle, finer near the photon sphere) until they escape, fall in (the shadow) or meet the disc. An escaping ray takes its light from the finished frame where its direction is on screen, else from the sky dome. The disc has a thin disc's temperature profile, Doppler beaming and gravitational redshift, coloured as a blackbody; its brightness is shown as the square root of the true range, so its outer parts stay in view. About 4 ms when a lensed view fills the screen at 3200 × 1800.

With the tree, GPU time on the development Mac is about 7 to 14 ms a frame from 12 pc to 1.5 kpc out. The formats are in [docs/data-format.md](docs/data-format.md).

## Data credits

- HYG Database v4.1, astronexus (David Nash), [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). It is derived from Hipparcos, the Yale Bright Star Catalog and the Gliese Catalog of Nearby Stars. Builds derived from it carry the same licence.
- Enrichment data (`sc-pipeline enrich`):
  - This research has made use of the SIMBAD database, operated at CDS, Strasbourg, France (Wenger et al. 2000, A&AS 143, 9).
  - This research has made use of the NASA Exoplanet Archive, which is operated by the California Institute of Technology under contract with the National Aeronautics and Space Administration under the Exoplanet Exploration Program. It includes TESS Project Candidates.
  - The Extrasolar Planets Encyclopaedia, [exoplanet.eu](https://exoplanet.eu) (Schneider et al. 2011, A&A 532, A79).
  - The Washington Double Star Catalog and the Sixth Catalog of Orbits of Visual Binary Stars, maintained at the U.S. Naval Observatory (Mason et al. 2001, AJ 122, 3466).
- Solar System (`sc-pipeline enrich`): ephemerides and physical data from NASA/JPL Solar System Dynamics (approximate planetary positions, satellite mean elements, the Small-Body Database and Horizons); rotation models from the IAU WGCCRE (Archinal et al. 2018). Planet image maps by [Solar System Scope](https://www.solarsystemscope.com/textures/), [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/), based on NASA data. Moon, dwarf planet and asteroid maps from the [USGS Astrogeology Science Center](https://astrogeology.usgs.gov/) and NASA/JPL mission mosaics (Voyager, Galileo, Cassini, New Horizons, Dawn, Viking; public domain). Haumea's shape and pole from Ortiz et al. 2017 (Nature 550, 219). Rotation models of small moons and small bodies from NAIF's PCK (pck00011). Shape models from the [PDS Small Bodies Node](https://sbn.psi.edu/) (Thomas; Gaskell; Stooke; Hudson & Ostro; Nolan; Brozovic; the Rosetta OSIRIS, Deep Impact, Stardust, DART and New Horizons teams) and JAXA's DARTS archive (Hayabusa2, Watanabe et al. 2019). Exoplanet radii estimated from masses with Chen & Kipping 2017 (ApJ 834, 17).
- Gaia DR4 star tree (`sc-pipeline star-tree`): Gaia DR4 (Gaia Collaboration 2026), ESA Gaia mission, processed by the Gaia DPAC, [CC BY-SA 3.0 IGO](https://creativecommons.org/licenses/by-sa/3.0/igo/). Distance prior from Gaia DR3 with Bailer-Jones et al. 2021 (AJ 161, 147) distances; Magellanic Cloud distances from Pietrzyński et al. 2019 and Graczyk et al. 2020.
- Gaia stars and sky dome (`sc-pipeline enrich`): this work has made use of data from the European Space Agency (ESA) mission [Gaia](https://www.cosmos.esa.int/gaia), processed by the Gaia Data Processing and Analysis Consortium ([DPAC](https://www.cosmos.esa.int/web/gaia/dpac/consortium)). Distances: Bailer-Jones et al. 2021 (AJ 161, 147). Gaia DR3 (Gaia Collaboration, Vallenari et al. 2023, A&A 674, A1), [CC BY-SA 3.0 IGO](https://creativecommons.org/licenses/by-sa/3.0/igo/). Photometric relations from Riello et al. 2021 (A&A 649, A3) and Mucciarelli & Bellazzini 2020 (RNAAS 4, 52). H-alpha: Finkbeiner 2003 (ApJS 146, 407), a composite of the Wisconsin H-Alpha Mapper (WHAM; Haffner et al. 2003), the Virginia Tech Spectral-Line Survey (VTSS; Dennison et al. 1998) and the Southern H-Alpha Sky Survey Atlas (SHASSA; Gaustad et al. 2001), from NASA's LAMBDA archive.
- Black holes (`sc-pipeline enrich`): Gaia DR4 (ESA/Gaia/DPAC; Gaia Collaboration, *Dormant black holes discovered in binaries*), BlackCAT (Corral-Santana et al. 2016, A&A 587, A61, via VizieR), Cygnus X-1 (Miller-Jones et al. 2021, Science 371, 1046), Sagittarius A\* (GRAVITY Collaboration 2022, A&A 657, L12; Reid & Brunthaler 2004, ApJ 616, 872).
- Nebulae (`sc-pipeline enrich`): images under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/): Orion Nebula, ESO/G. Beccari; Lagoon Nebula, ESO/VPHAS+ team; Helix Nebula, ESO; Ring Nebula, KPNO/NOIRLab/NSF/AURA/Adam Block; Dumbbell Nebula, T.A. Rector (University of Alaska Anchorage) and H. Schweiker (WIYN and NOIRLab/NSF/AURA); Crab Nebula, KPNO/NOIRLab/NSF/AURA, image processing T.A. Rector (University of Alaska Anchorage/NSF NOIRLab); Carina Nebula, ESO, acknowledgement VPHAS+ Consortium/Cambridge Astronomical Survey Unit; Tarantula Nebula, ESO/R. Fosbury (ST-ECF); Eagle, Omega, Trifid and Horsehead Nebulae, ESO; Rosette Nebula, KPNO/NOIRLab/NSF/AURA/Walter Mulligan/Flynn Haase. Images were cropped to an ellipse, their stars removed and their brightness recalibrated; source pages are in `nebulae.tsv`. Distances from Gaia parallaxes via SIMBAD (cluster parallaxes from Kuhn et al. 2019, ApJ 870, 32), and for the Crab from Trimble 1973 (PASP 85, 579). Other distances: Schaefer et al. 2016 (AJ 152, 213), Kounkel et al. 2017 (ApJ 834, 142), Zucker et al. 2020 (A&A 633, A51), Rygl et al. 2012 (A&A 539, A79), Fesen et al. 2021 (arXiv:2109.05368), Dodson et al. 2003 (ApJ 596, 1137), Purcell et al. 2015 (ApJ 804, 112) and Dzib et al. 2018. Astrometry refitted to Gaia DR3 (Gaia DR4 where its columns are on disk).
- Large nebulae (`sc-pipeline enrich`): survey mosaics from the Digitized Sky Surveys (credited below) and the Southern H-Alpha Sky Survey Atlas (SHASSA; Gaustad et al. 2001, PASP 113, 1326), supported by the National Science Foundation; both through CDS's HiPS and hips2fits services.
- Galaxies and large nebulae from the DSS (`sc-pipeline enrich`): the Digitized Sky Surveys were produced at the Space Telescope Science Institute under U.S. Government grant NAG W-2166. The images of these surveys are based on photographic data obtained using the Oschin Schmidt Telescope on Palomar Mountain and the UK Schmidt Telescope. The plates were processed into the present compressed digital form with the permission of these institutions. DSS2 colour HiPS and the hips2fits service: CDS, Strasbourg. Distances: Pietrzyński et al. 2019 (Nature 567, 200), Graczyk et al. 2020 (ApJ 904, 13), Li et al. 2021 (ApJ 920, 84) and Breuval et al. 2023 (ApJ 951, 118). Andromeda's and Triangulum's total V from the Third Reference Catalogue of Bright Galaxies (de Vaucouleurs et al. 1991).
