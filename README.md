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
uv run sc-pipeline info ../data/build/hyg41
uv run pytest
```

## Engine quick start (macOS)

```sh
cd engine
cmake -S . -B build -G Ninja && cmake --build build
./build/stellar                      # loads data/build/hyg41/stars.scst
./build/stellar --help               # options; press H in the window for controls
```

Layout: `src/rhi/` holds the GPU abstraction (Metal backend in `rhi/metal/`). `src/platform/` holds the window and input (Cocoa in `platform/macos/`). `src/render/` holds the camera and star renderer, and `shaders/` holds the Metal shaders. Only `rhi/metal/` and `platform/macos/` are macOS-specific.

Data goes under `data/`. Set `SC_DATA_DIR` to put it somewhere else, such as an external drive. The output format is specified in [docs/data-format.md](docs/data-format.md).

## Data credits

- HYG Database v4.1, astronexus (David Nash), [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). It is derived from Hipparcos, the Yale Bright Star Catalog and the Gliese Catalog of Nearby Stars. Builds derived from it carry the same licence.
- Gaia data (planned): ESA mission *Gaia*, processed by the Gaia DPAC.
