"""The quick interface: module-level functions for a Python console.

    import fvoyager as fv
    fv.show(a)                  # into the viewer, as target "image"
    fv.show(b, "dark")          # as "dark"; later fv.show(c) updates "dark"
    a2 = fv.get()               # what the current view shows, as numpy
    fv.open("/data/flat1.fits") # a file into the viewer
    fv.header()["EXPTIME"]
    fv.levels("zscale")

They work on a current viewer, as pyplot works on a current figure: the
first call connects to the viewer most recently started on this machine,
`fv.connect(...)` makes the viewer it returns current, and `fv.viewer()`
hands over the full `Viewer` for everything else.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Dict, Iterator, List, Optional, Tuple, Union

import numpy as np

from . import client as _client
from .client import CutLine, FVoyagerError, Roi, Viewer
from .connection import has_gone, list_viewers

__all__ = [
    "Header",
    "close",
    "connect",
    "cut_line",
    "cut_lines",
    "get",
    "header",
    "levels",
    "open",
    "roi",
    "rois",
    "show",
    "start",
    "targets",
    "use",
    "viewer",
    "wait_for_roi",
]

_current: Optional[Viewer] = None
_last_name: Optional[str] = None
_chosen = False     # the current viewer was asked for, not just the newest one

#: What get() and header() return for a mosaic: {layer name: ...}.
ArrayOrLayers = Union[np.ndarray, Dict[str, np.ndarray]]


def connect(
    name: Optional[str] = None,
    *,
    ssh: Optional[str] = None,
    runtime_dir: Optional[Union[str, Path]] = None,
    timeout: float = 10.0,
) -> Viewer:
    """Connects to a running viewer, and makes it the current one for the
    quick functions (fv.show(), fv.get(), ...).

    name: a viewer name ("fvoyager", "fvoyager-2", ...); default: the most
        recently started viewer (a headless fvoyager-server only if no
        viewer is running).
    ssh: "user@host" to reach a viewer on another machine through an SSH
        tunnel (needs the `ssh` command and key-based login).
    runtime_dir: where to look for connection files (default: this machine's
        runtime directory, or the remote one with ssh).
    """
    global _chosen
    v = _client.connect(name, ssh=ssh, runtime_dir=runtime_dir, timeout=timeout)
    use(v)
    _chosen = bool(name or ssh or runtime_dir)
    return v


def use(v: Viewer) -> None:
    """Makes `v` the viewer the quick functions talk to."""
    global _current, _last_name, _chosen
    if _current is not None and _current is not v:
        _last_name = None
    _current = v
    _chosen = True


def _connect_newest(name: str) -> Viewer:
    """Connects to viewer `name`, which was picked for being the newest."""
    global _chosen
    v = connect(name)
    _chosen = False
    return v


def _replacement(old: Viewer) -> Optional[Viewer]:
    """After the current viewer has ended: the one now running under its
    name. None if there is none and any other will do; a viewer that was
    asked for is not exchanged for another."""
    global _chosen
    directory = old.info.path.parent if old.info.path is not None else None
    running = list_viewers(directory)
    if any(i.name == old.info.name and (i.window or _chosen) for i in running):
        chosen = _chosen
        v = connect(old.info.name, runtime_dir=directory, timeout=old.timeout)
        _chosen = chosen
        old.close()
        return v
    if _chosen:
        others = ", ".join(f'fv.connect("{i.name}")' for i in running)
        raise ConnectionError(
            f"viewer {old.info.name!r} has been closed: start it again, or use fv.connect() for another"
            + (f" (running: {others})" if others else "")
        )
    old.close()
    return None


def viewer(*, start: Union[bool, str] = False) -> Viewer:
    """The current viewer, connecting to the most recently started one on
    this machine if there is none yet (never a headless fvoyager-server by
    itself: connect() to one by name). start=True starts a viewer when none
    is running (see start()).

    If the current viewer has been closed and started again, this connects
    to the new one; its targets and the callbacks set with on() are gone."""
    if _current is not None and not _current._closed:
        if _current._tunnel is not None or not has_gone(_current.info):
            return _current
        v = _replacement(_current)
        if v is not None:
            return v
    running = list_viewers()
    for info in running:
        if info.window:
            return _connect_newest(info.name)
    if not start:
        servers = ", ".join(f'fv.connect("{i.name}")' for i in running)
        raise ConnectionError(
            "no FVoyager viewer is running: start one, or pass start=True "
            "(e.g. fv.show(a, start=True)) to have Python start it"
            + (f"; to use a server without a window: {servers}" if servers else "")
        )
    return start_viewer(None if start is True else str(start))


def _executable(executable: Optional[str]) -> str:
    candidates = [executable, os.environ.get("FVOYAGER")]
    for c in candidates:
        if c:
            return c
    found = shutil.which("fvoyager")
    if found:
        return found
    raise FileNotFoundError(
        "cannot find the fvoyager program: put it on PATH, set FVOYAGER to its "
        "path, or pass start='/path/to/fvoyager'"
    )


def start_viewer(executable: Optional[str] = None, *args: str, timeout: float = 30.0) -> Viewer:
    """Starts a viewer, waits until it accepts connections and makes it
    current. `executable`: the fvoyager program (default: $FVOYAGER, else
    `fvoyager` on PATH); `args` are passed to it. The viewer keeps running
    after Python exits."""
    exe = _executable(executable)
    kwargs: Dict[str, Any] = {
        "stdin": subprocess.DEVNULL, "stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
    if sys.platform == "win32":
        kwargs["creationflags"] = subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        kwargs["start_new_session"] = True
    proc = subprocess.Popen([exe, *args], **kwargs)
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for info in list_viewers():
            if info.pid == proc.pid:
                return _connect_newest(info.name)
        code = proc.poll()
        if code is not None:
            raise RuntimeError(f"{exe} exited with code {code} before it accepted connections")
        time.sleep(0.2)
    raise TimeoutError(f"{exe} did not accept connections within {timeout:g} s")


start = start_viewer


def show(data: Any, name: Optional[str] = None, *, start: Union[bool, str] = False, **kwargs: Any) -> str:
    """Shows an array (or a {layer name: array} dict, or a list of arrays or
    Layers, as a mosaic) in the viewer and returns the target's name.

    name: the target to create or update; default: the name the last
        show() used, at first "image". Updating keeps zoom, pan and levels.
    start: True starts a viewer if none is running (or a path to the
        fvoyager program to start).

    Other keywords are Viewer.show()'s: origin="upper", metadata=,
    labels=, reset_view=, reset_levels=, ...
    """
    global _last_name
    v = viewer(start=start)
    target = name or _last_name or "image"
    v.show(data, target, **kwargs)
    _last_name = target
    return target


def get(name: Optional[str] = None, *, plane: Optional[int] = None, origin: str = "lower") -> ArrayOrLayers:
    """The pixels of target `name` as numpy; default: what the current view
    shows (an opened file included).

    Warning: a target with several layers (a mosaic, such as a file shown
    as all its HDUs) gives a {layer name: array} dict, not one array; use
    Viewer.frame(name).layers() for their placement. A cube gives all its
    planes unless plane= picks one.
    """
    return viewer().frame(name or "").data(origin=origin, plane=plane)


def open(
    path: Union[str, Path], name: str = "", hdu: Optional[Union[int, str]] = None, whole_exposure: Optional[bool] = None
) -> str:
    """Opens a file, or an array on a Tiled server
    ("tiled://host/path/to/array"), in the viewer as a target, shows it in the current view,
    and returns its name. hdu: one entry, by index or name (EXTNAME, HDF5
    path); default: as the viewer would open it. whole_exposure=True: with the
    other files of its exposure (Viewer.open_file)."""
    v = viewer()
    file = path if "://" in str(path) else Path(path).expanduser().resolve()
    target = v.open_file(file, name=name, hdu=hdu, whole_exposure=whole_exposure).name
    try:
        v.show_in("", target)
    except FVoyagerError as e:
        if e.code != "unsupported":   # a server has no views
            raise
    return target


class Header(List[Tuple[str, str, str]]):
    """Header records (key, value, comment), as the Header panel lists them.
    h["EXPTIME"] is the first value for that key (a string, as written);
    "key" in h, h.get(key, default) and h.keys() work as for a dict."""

    def __getitem__(self, key: Any) -> Any:  # type: ignore[override]
        if isinstance(key, str):
            for k, value, _ in self:
                if k == key:
                    return value
            raise KeyError(key)
        return super().__getitem__(key)

    def __contains__(self, key: object) -> bool:
        if isinstance(key, str):
            return any(k == key for k, _, _ in self)
        return super().__contains__(key)

    def get(self, key: str, default: Any = None) -> Any:
        try:
            return self[key]
        except KeyError:
            return default

    def keys(self) -> List[str]:
        return [k for k, _, _ in self]

    def items(self) -> Iterator[Tuple[str, str]]:
        return ((k, v) for k, v, _ in self)


def header(name: Optional[str] = None, layer: str = "") -> Union[Header, Dict[str, Header]]:
    """The header of target `name` (default: what the current view shows),
    without its pixels.

    Warning: for a mosaic, a {layer name: Header} dict unless layer= names
    one.
    """
    got = viewer().frame(name or "").header(layer)
    if isinstance(got, dict):
        return {k: Header(v) for k, v in got.items()}
    return Header(got)


def rois(name: Optional[str] = None) -> List[Roi]:
    """The ROIs on target `name` (default: the one shown), each with
    data(), stats(), mask(), pixels, ..."""
    return viewer().frame(name or "").rois()


def roi(roi_name: Optional[str] = None, *, name: Optional[str] = None) -> Roi:
    """The ROI `roi_name` of target `name` (default: the one shown), by
    default the only or last drawn one: fv.roi().data() is its pixels,
    fv.roi().stats() their statistics."""
    found = rois(name)
    if not found:
        raise FVoyagerError("not_found", "no ROI is drawn")
    if not roi_name:
        return found[-1]
    for r in found:
        if r.name == roi_name:
            return r
    raise FVoyagerError("not_found", f"no ROI named {roi_name!r} (there are: {', '.join(r.name for r in found)})")


def wait_for_roi(name: Optional[str] = None, *, timeout: Optional[float] = None) -> Roi:
    """Waits until an ROI is drawn, moved or resized in the viewer, on
    target `name` (default: any), and returns it. TimeoutError after
    `timeout` seconds (None: never)."""
    return viewer().frame(name or "").wait_for_roi(timeout)


def cut_lines() -> List[CutLine]:
    """The cut lines drawn in the viewer, each with its profile: `distance`
    and `value`."""
    return viewer().cut_lines()


def cut_line(name: Optional[str] = None) -> CutLine:
    """The cut line `name`; default: the selected one, else the last."""
    return viewer().cut_line(name)


def levels(low: Union[float, str, None] = None, high: Optional[float] = None, *, name: Optional[str] = None,
           **kwargs: Any) -> None:
    """Sets the display levels of target `name` (default: the one shown):
    levels(0, 1000), or a mode: levels("zscale"), "minmax", "percentile",
    "sigma". Other keywords are Target.set_display()'s (stretch=,
    colormap=, percent=, ...)."""
    if high is not None and (low is None or isinstance(low, str)):
        what = f"levels({low!r}) takes no second value" if isinstance(low, str) else "levels(low, high) needs both"
        raise TypeError(what + (f"; for a target: levels({low!r}, name={high!r})" if isinstance(high, str) else ""))
    if isinstance(high, str):
        raise TypeError(f"levels(low, high) needs two numbers; for a target: name={high!r}")
    t = viewer().frame(name or "")
    if isinstance(low, str):
        t.set_display(auto_levels=low, **kwargs)
    elif low is not None:
        if high is None:
            raise TypeError("levels(low, high) needs both")
        t.set_display(levels=(float(low), float(high)), **kwargs)
    else:
        t.set_display(**kwargs)


def close(name: Optional[str] = None) -> None:
    """Closes target `name` (default: the one shown) in the viewer."""
    t = viewer().frame(name or "")
    if not t.name:
        t = viewer().frame(t.info().name)
    t.close()


def targets() -> List[str]:
    """The names of the viewer's targets (opened files, images from Python,
    Image Math results)."""
    return [t.name for t in viewer().targets()]
