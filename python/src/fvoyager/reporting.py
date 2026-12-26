"""Reports of bugs in this package, sent to its developers through sentry.io.

Off unless you turn it on, and only with ``pip install "fvoyager[reporting]"``:

    import fvoyager.reporting
    fvoyager.reporting.enable()

or, for every script, with the environment variable
``FVOYAGER_REPORTS_SEND=yes`` (the viewer's own setting, reports.send).

What is reported is an exception that starts inside this package and that
the package did not raise on purpose: a bug here, not a wrong argument, a
missing file or an error in your code. A report holds the exception's class
and message, without what looks like a file name, the names and line numbers
of this package's functions it passed through, and the versions of fvoyager,
Python and the system. It never holds variables, source code or your own
functions' names. A Sentry of your own is left alone: this package uses a
separate client, and changes nothing global in it.
"""

import atexit
import functools
import inspect
import linecache
import platform
import re
import threading
from pathlib import Path
from types import TracebackType
from typing import Any, Callable, Dict, List, Optional, Set, Tuple

__all__ = ["disable", "enable", "enabled"]

_PACKAGE = Path(__file__).resolve().parent
_MAX_REPORTS = 20   # in one run

_lock = threading.Lock()
_client: Any = None
_sent: Set[Tuple[Any, ...]] = set()
_wrapped: List[Tuple[type, str, Any]] = []


def enabled() -> bool:
    """Whether reports are being sent."""
    return _client is not None


def enable(dsn: Optional[str] = None) -> None:
    """Start reporting bugs in this package, until disable() or the end of
    the program. `dsn`: a Sentry project of your own, instead of FVoyager's.
    Raises RuntimeError if reports cannot be sent."""
    global _client
    from ._dsn import DSN

    dsn = dsn or DSN
    if not dsn:
        raise RuntimeError("this copy of fvoyager has nowhere to send reports (only released packages do); "
                           "give enable() a Sentry DSN of your own")
    try:
        import sentry_sdk
    except ImportError as e:
        raise RuntimeError('error reports need sentry-sdk: pip install "fvoyager[reporting]"') from e
    from . import __version__

    with _lock:
        if _client is not None:
            return
        _client = sentry_sdk.Client(
            dsn=dsn,
            release=f"fvoyager-python@{__version__}",
            environment="development" if "post" in __version__ or "dev" in __version__ else "release",
            # Nothing that hooks into the program or looks at its data; the
            # events are made in _report().
            default_integrations=False,
            auto_enabling_integrations=False,
            max_breadcrumbs=0,
            before_send=_strip,
        )
        _wrap_methods()
    atexit.register(disable)


def disable() -> None:
    """Stop reporting, after giving reports a moment to go out."""
    global _client
    with _lock:
        client, _client = _client, None
        while _wrapped:
            cls, name, original = _wrapped.pop()
            setattr(cls, name, original)
    atexit.unregister(disable)
    if client is not None:
        client.close(timeout=2.0)


def _strip(event: Dict[str, Any], hint: Any) -> Dict[str, Any]:
    event.pop("server_name", None)   # the computer's name
    return event


def _wrap_methods() -> None:
    from .client import Roi, Target, Viewer
    from .ssh import SshTunnel

    for cls in (Viewer, Target, Roi, SshTunnel):
        for name, function in list(vars(cls).items()):
            if inspect.isfunction(function) and (name == "__init__" or not name.startswith("_")):
                _wrapped.append((cls, name, function))
                setattr(cls, name, _watched(function))


def _watched(function: Callable[..., Any]) -> Callable[..., Any]:
    @functools.wraps(function)
    def call(*args: Any, **kwargs: Any) -> Any:
        try:
            return function(*args, **kwargs)
        except Exception as e:
            try:
                _report(e)
            except Exception:   # reporting must never hide the error itself
                pass
            raise

    return call


def _scrub(message: str) -> str:
    """`message` without quoted text, paths and file names (as the viewer's
    fv::reporting::scrub)."""
    message = re.sub(r"(?<!\w)(['\"`]).*['\"`]", "<...>", message)
    return re.sub(r"\S*[/\\~]\S*|\S+\.[A-Za-z]\S*", "<...>", message)


def _frames(traceback: Optional[TracebackType]) -> List[Tuple[Path, str, int]]:
    out = []
    while traceback is not None:
        code = traceback.tb_frame.f_code
        out.append((Path(code.co_filename), code.co_name, traceback.tb_lineno))
        traceback = traceback.tb_next
    return out


def _is_ours(path: Path) -> bool:
    return _PACKAGE in path.parents and path != Path(__file__).resolve()


def _is_bug(error: Exception, frames: List[Tuple[Path, str, int]]) -> bool:
    """What the exception's class says (`reportable`). Python's own classes
    do not: those are bugs unless raised on purpose, by a `raise` here."""
    if type(error).__module__.split(".")[0] == __package__ and hasattr(type(error), "reportable"):
        return bool(type(error).reportable)   # type: ignore[attr-defined]
    if isinstance(error, OSError) or not frames:
        return False
    path, _, line = frames[-1]   # where it started
    if not _is_ours(path):
        return False
    return not linecache.getline(str(path), line).lstrip().startswith("raise")


def _report(error: Exception) -> None:
    client = _client
    if client is None or getattr(error, "_fvoyager_seen", False):
        return
    frames = _frames(error.__traceback__)
    if not _is_bug(error, frames):
        return
    error._fvoyager_seen = True   # type: ignore[attr-defined]  # once, not at every method it passes
    ours = [(path.relative_to(_PACKAGE).as_posix(), name, line) for path, name, line in frames if _is_ours(path)]
    key = (type(error).__name__, *ours[-1])
    with _lock:
        if key in _sent or len(_sent) >= _MAX_REPORTS:
            return
        _sent.add(key)
    client.capture_event({
        "level": "error",
        "exception": {"values": [{
            "type": type(error).__name__,
            # Python's own words for these name code ("no attribute 'x'"), not data.
            "value": str(error) if isinstance(error, (AttributeError, NameError)) else _scrub(str(error)),
            "stacktrace": {"frames": [
                {"filename": f"fvoyager/{path}", "function": name, "lineno": line, "in_app": True}
                for path, name, line in ours]},
        }]},
        "contexts": {
            "runtime": {"name": platform.python_implementation(), "version": platform.python_version()},
            "os": {"name": platform.system(), "version": platform.release()},
        },
    })
