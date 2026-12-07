"""Gaia DR4's sources, the columns the star tree needs, from ESA's bulk download.

DR4's gaia_source is 2,812 Parquet files (581 GB, 123 columns). Parquet stores each column in
its own byte ranges, so only the COLUMNS here are read, over HTTP range requests: about a sixth
of the bytes, fetched as a few large requests in parallel (each request costs about a second of
latency). Each file's columns are written to data/raw/gaia_dr4/columns/ (zstd Parquet,
float32: 0.1" in position, far below anything drawn), so an interrupted download resumes where
it stopped.
"""

import io
import threading
import time
import urllib.request
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

import pyarrow as pa
import pyarrow.parquet as pq

from . import net

CDN = "https://cdn.gea.esac.esa.int/Gaia/gdr4/GaiaSource/"
ATTRIBUTION = ("Gaia DR4 (Gaia Collaboration 2026), ESA Gaia mission, processed by the Gaia DPAC; "
               "licence CC BY-SA 3.0 IGO.")
# Column -> stored type.
COLUMNS = {
    "source_id": pa.int64(), "ra": pa.float32(), "dec": pa.float32(),
    "parallax": pa.float32(), "parallax_error": pa.float32(),
    "pmra": pa.float32(), "pmdec": pa.float32(),
    "phot_g_mean_mag": pa.float32(), "bp_rp": pa.float32(), "distance_gspphot": pa.float32(),
}
WORKERS = 8


def _get_range(url: str, start: int, n: int) -> bytes:
    def once() -> bytes:
        req = urllib.request.Request(url, headers={"User-Agent": net.USER_AGENT,
                                                   "Range": f"bytes={start}-{start + n - 1}"})
        data = net._read(req, timeout=300)
        if len(data) != n:
            raise net.ServiceError(f"short read: {len(data)} of {n} bytes")
        return data
    return net._with_retries(once, f"{url} @{start}", attempts=5)


class _SparseFile(io.RawIOBase):
    """A file of `size` bytes of which only some ranges are held; reading elsewhere is an error.
    Parquet's reader seeks to the footer and the column chunks it needs, all of which are held."""

    def __init__(self, size: int, ranges: dict[int, bytes]):
        self.size, self.pos = size, 0
        self.starts = sorted(ranges)
        self.ranges = ranges

    def readable(self) -> bool:
        return True

    def seekable(self) -> bool:
        return True

    def tell(self) -> int:
        return self.pos

    def seek(self, offset: int, whence: int = 0) -> int:
        self.pos = offset if whence == 0 else (self.pos + offset if whence == 1 else self.size + offset)
        return self.pos

    def readinto(self, b) -> int:
        """Fills b from the held ranges, across range boundaries (a column chunk can span two)."""
        import bisect
        n = min(len(b), self.size - self.pos)
        done = 0
        while done < n:
            i = bisect.bisect_right(self.starts, self.pos) - 1
            data = self.ranges[self.starts[i]] if i >= 0 else b""
            off = self.pos - self.starts[i] if i >= 0 else 0
            if off >= len(data):
                raise IOError(f"byte {self.pos} not fetched")
            k = min(n - done, len(data) - off)
            b[done:done + k] = data[off:off + k]
            self.pos += k
            done += k
        return done


TAIL = 1 << 20   # the footer (metadata) is read with the last MiB
GAP = 1 << 20    # column chunks closer than this are fetched in one request


def _ranges_needed(md, size: int) -> list[tuple[int, int]]:
    """(start, length) of every wanted column chunk, merged where close."""
    names = [md.schema.column(i).name for i in range(md.num_columns)]
    want = [names.index(c) for c in COLUMNS]
    spans = []
    for rg in range(md.num_row_groups):
        g = md.row_group(rg)
        for c in want:
            cc = g.column(c)
            start = cc.dictionary_page_offset if cc.has_dictionary_page and cc.dictionary_page_offset else cc.data_page_offset
            spans.append((start, start + cc.total_compressed_size))
    spans.sort()
    merged = [list(spans[0])]
    for a, b in spans[1:]:
        if a - merged[-1][1] <= GAP:
            merged[-1][1] = max(merged[-1][1], b)
        else:
            merged.append([a, b])
    return [(a, b - a) for a, b in merged]


def file_list(refetch: bool = False) -> list[tuple[str, int]]:
    """(path under GaiaSource/, size in bytes) of every data file."""
    path = net.cached(net.raw_dir("gaia_dr4") / "_data_file_sizes.txt",
                      lambda: net.get(CDN + "_data_file_sizes.txt"), refetch)
    out = []
    for line in path.read_text().splitlines():
        name, size = line.rsplit("\t", 1)
        out.append((name.removeprefix("./"), int(size)))
    return out


def _local(name: str) -> Path:
    return net.raw_dir("gaia_dr4") / "columns" / (Path(name).stem + ".parquet")


def fetch_file(name: str, size: int) -> tuple[int, int]:
    """Read COLUMNS of one remote file into its local copy. -> (rows, bytes downloaded): the
    footer first, then every needed column chunk at once (requests in parallel: each costs about
    a second of latency whatever its size)."""
    out = _local(name)
    if out.exists():
        return 0, 0
    url = CDN + name
    tail_start = max(0, size - TAIL)
    ranges = {tail_start: _get_range(url, tail_start, size - tail_start)}
    md = pq.read_metadata(_SparseFile(size, ranges))
    need = []
    for a, n in _ranges_needed(md, size):
        end = min(a + n, tail_start)          # the tail is already held
        if end > a:
            need.append((a, end - a))
    with ThreadPoolExecutor(8) as pool:
        for (a, _), data in zip(need, pool.map(lambda r: _get_range(url, *r), need)):
            ranges[a] = data
    got = sum(len(v) for v in ranges.values())
    t = pq.ParquetFile(_SparseFile(size, ranges)).read(columns=list(COLUMNS))
    t = t.cast(pa.schema([(c, ty) for c, ty in COLUMNS.items()]))
    out.parent.mkdir(parents=True, exist_ok=True)
    tmp = out.with_suffix(".part")
    pq.write_table(t, tmp, compression="zstd", compression_level=3)
    tmp.replace(out)
    return t.num_rows, got


def fetch(refetch: bool = False, limit: int | None = None) -> list[Path]:
    """Every file's columns (limit: only the first files, for testing). Resumes: files already
    copied are skipped."""
    files = file_list(refetch)[:limit]
    todo = [(n, s) for n, s in files if refetch or not _local(n).exists()]
    if todo:
        print(f"  Gaia DR4: {len(files) - len(todo):,} of {len(files):,} files already copied; "
              f"reading {len(COLUMNS)} columns of {len(todo):,} more")
    done, rows, got, t0 = 0, 0, 0, time.time()
    lock = threading.Lock()
    with ThreadPoolExecutor(WORKERS) as pool:
        futures = {pool.submit(fetch_file, n, s): n for n, s in todo}
        failed = []
        for fut in as_completed(futures):
            try:
                r, b = fut.result()
            except Exception as e:  # one bad file must not stop the rest; a rerun retries it
                failed.append(futures[fut])
                print(f"  {futures[fut]}: {e}", flush=True)
                r, b = 0, 0
            with lock:
                done, rows, got = done + 1, rows + r, got + b
                if done % 25 == 0 or done == len(todo):
                    dt = time.time() - t0
                    left = (len(todo) - done) * dt / done
                    print(f"  {done:,}/{len(todo):,} files, {rows / 1e6:,.0f} M sources, {got / 1e9:.1f} GB "
                          f"({got / 1e6 / dt:.1f} MB/s), about {left / 60:.0f} min left", flush=True)
    if todo and failed:
        raise net.ServiceError(f"{len(failed)} files failed (run again to retry them)")
    return [_local(n) for n, _ in files]
