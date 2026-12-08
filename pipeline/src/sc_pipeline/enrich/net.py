"""HTTP access to the archive services: mirrors, retries, long timeouts, cached raw files.

Every download is written to data/raw/<source>/ first (via a .part file, so an interrupted
download is never mistaken for a complete one) and reused on later runs unless refetch=True.
"""

import http.client
import ssl
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path
from typing import Callable

from .. import data_dir

try:  # verify TLS against the operating system's trust store (it has roots, such as Sectigo
    # R46 behind JPL's servers, that an older OpenSSL bundle may lack)
    import truststore

    _SSL_CONTEXT: ssl.SSLContext | None = truststore.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
except ImportError:
    _SSL_CONTEXT = None

USER_AGENT = "sc-pipeline/0.1 (stellar cartography data pipeline)"

# CDS services have mirrors; when Strasbourg is down, Harvard (CfA) usually is not.
SIMBAD_TAP = [
    "https://simbad.cds.unistra.fr/simbad/sim-tap/sync",
    "https://simbad.harvard.edu/simbad/sim-tap/sync",
]
VIZIER_ASU = [
    "https://vizier.cds.unistra.fr/viz-bin/asu-tsv",
    "https://vizier.cfa.harvard.edu/viz-bin/asu-tsv",
]
NASA_TAP = "https://exoplanetarchive.ipac.caltech.edu/TAP/sync"
EXOPLANET_EU_CSV = "https://exoplanet.eu/catalog/csv/"
ORB6_URLS = [
    "https://www.astro.gsu.edu/wds/orb6/orb6orbits.txt",
    "https://crf.usno.navy.mil/data_products/WDS/orb6/orb6orbits.txt",
]


class ServiceError(RuntimeError):
    pass


def raw_dir(source: str) -> Path:
    d = data_dir() / "raw" / source
    d.mkdir(parents=True, exist_ok=True)
    return d


def _read(req: urllib.request.Request, timeout: float, allow_html: bool = False) -> bytes:
    with urllib.request.urlopen(req, timeout=timeout, context=_SSL_CONTEXT) as r:
        body = r.read()
    # CDS answers an outage with an HTML page; never take that for data (unless the data is a
    # web page, as JPL's element tables are).
    head = body[:200].lstrip().lower()
    if not allow_html and (head.startswith(b"<!doctype html") or head.startswith(b"<html")):
        raise ServiceError(f"{req.full_url[:80]}: got an HTML page instead of data (service down?)")
    return body


def _with_retries(fn: Callable[[], bytes], what: str, attempts: int = 3) -> bytes:
    last: Exception | None = None
    for i in range(attempts):
        try:
            return fn()
        except (urllib.error.URLError, TimeoutError, ServiceError, ConnectionError, http.client.HTTPException) as e:
            last = e
            if isinstance(e, urllib.error.HTTPError) and 400 <= e.code < 500 and e.code != 429:
                break  # a bad request will not get better
            time.sleep(2.0 * (i + 1))
    raise ServiceError(f"{what}: {last}")


def get(url: str, params: dict[str, str] | None = None, timeout: float = 900, allow_html: bool = False,
        attempts: int = 3) -> bytes:
    full = url + ("?" + urllib.parse.urlencode(params) if params else "")
    req = urllib.request.Request(full, headers={"User-Agent": USER_AGENT})
    return _with_retries(lambda: _read(req, timeout, allow_html), full[:100], attempts)


def tap_async(sync_url: str, params: dict[str, str], wait: float = 3600) -> bytes:
    """Run a TAP query as an async job (no request time limit: the job queues and runs) and
    return its result. sync_url is the service's .../sync endpoint."""
    base = sync_url.rsplit("/", 1)[0] + "/async"
    data = urllib.parse.urlencode({**params, "PHASE": "RUN"}).encode()
    req = urllib.request.Request(base, data=data, headers={"User-Agent": USER_AGENT})

    class _NoRedirect(urllib.request.HTTPRedirectHandler):
        def redirect_request(self, *a, **k):
            return None

    opener = urllib.request.build_opener(_NoRedirect, urllib.request.HTTPSHandler(context=_SSL_CONTEXT))
    try:
        with opener.open(req, timeout=300) as r:
            job = r.headers.get("Location") or r.geturl()
    except urllib.error.HTTPError as e:
        if e.code not in (301, 302, 303):
            raise ServiceError(f"{base}: {e}") from e
        job = e.headers["Location"]
    t0 = time.time()
    while True:
        phase = get(job + "/phase", timeout=120).decode().strip()
        if phase == "COMPLETED":
            return get(job + "/results/result", timeout=900)
        if phase in ("ERROR", "ABORTED"):
            raise ServiceError(f"{job}: {phase}: {get(job + '/error', timeout=120)[:400]!r}")
        if time.time() - t0 > wait:
            raise ServiceError(f"{job}: still {phase} after {wait:.0f} s")
        time.sleep(5.0)


def post_multipart(url: str, fields: dict[str, str], files: dict[str, tuple[str, bytes, str]],
                   timeout: float = 900) -> bytes:
    boundary = uuid.uuid4().hex
    parts: list[bytes] = []
    for k, v in fields.items():
        parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'.encode())
    for k, (filename, data, ctype) in files.items():
        parts.append(f'--{boundary}\r\nContent-Disposition: form-data; name="{k}"; filename="{filename}"\r\n'
                     f"Content-Type: {ctype}\r\n\r\n".encode() + data + b"\r\n")
    parts.append(f"--{boundary}--\r\n".encode())
    req = urllib.request.Request(url, data=b"".join(parts), method="POST",
                                 headers={"User-Agent": USER_AGENT,
                                          "Content-Type": f"multipart/form-data; boundary={boundary}"})
    return _with_retries(lambda: _read(req, timeout), url)


_failed_mirrors: set[str] = set()


def first_working(urls: list[str], fn: Callable[[str], bytes]) -> bytes:
    """fn(url) against each mirror in turn; the first that answers wins."""
    errors = []
    # A mirror that failed this session is tried last from then on.
    for u in sorted(urls, key=lambda u: u in _failed_mirrors):
        try:
            return fn(u)
        except ServiceError as e:
            errors.append(str(e))
            if u not in _failed_mirrors:
                print(f"  mirror failed, trying the next: {e}")
            _failed_mirrors.add(u)
    raise ServiceError("all mirrors failed:\n  " + "\n  ".join(errors))


def cached(path: Path, fetch: Callable[[], bytes], refetch: bool = False) -> Path:
    """Return path, downloading it with fetch() first if missing (or refetch)."""
    if path.exists() and not refetch:
        return path
    print(f"  fetching {path.name} ...", flush=True)
    t0 = time.time()
    data = fetch()
    tmp = path.with_suffix(path.suffix + ".part")
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp.write_bytes(data)
    tmp.replace(path)
    print(f"  {path.name}: {len(data) / 1e6:.1f} MB in {time.time() - t0:.0f} s")
    return path


def nasa_tap(query: str, timeout: float = 900) -> bytes:
    return get(NASA_TAP, {"query": query, "format": "csv"}, timeout)
