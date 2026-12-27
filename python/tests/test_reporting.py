"""Error reports: what is reported, what is in a report, and what is left alone."""

import json
import os
import subprocess
import sys
from pathlib import Path

import pytest

import fvoyager as fv
from fvoyager import client, reporting

sentry_sdk = pytest.importorskip("sentry_sdk")

DSN = "http://key@127.0.0.1:9/1"   # nothing listens there; events are caught before


@pytest.fixture
def sent(monkeypatch):
    """Reports on; yields the list of events they would send."""
    events = []
    reporting._sent.clear()
    reporting.enable(DSN)
    monkeypatch.setattr(reporting._client.transport, "capture_envelope",
                        lambda envelope: events.append(envelope.get_event()))
    yield events
    reporting.disable()


def _viewer():
    return client.Viewer.__new__(client.Viewer)


def test_off_by_default():
    assert not reporting.enabled()
    with pytest.raises(RuntimeError, match="nowhere to send"):
        reporting.enable()
    assert not reporting.enabled()


def test_a_bug_is_reported_once(sent, monkeypatch):
    v = _viewer()   # without its connection: AttributeError deep in the client
    secret_argument = "/data/secret/night1.fits"
    for _ in range(3):
        with pytest.raises(AttributeError):
            v.list_hdus(secret_argument)
    assert len(sent) == 1
    exception = sent[0]["exception"]["values"][0]
    assert exception["type"] == "AttributeError"
    assert exception["value"].startswith("'Viewer' object has no attribute")
    frames = exception["stacktrace"]["frames"]
    assert [f["function"] for f in frames][0] == "list_hdus"
    assert all(set(f) <= {"filename", "function", "lineno", "in_app"} for f in frames)
    text = json.dumps(sent[0], default=str)
    assert "secret" not in text
    assert "test_reporting" not in text   # nor the caller's own functions
    assert str(Path.home()) not in text
    assert "server_name" not in sent[0]


def test_ordinary_errors_are_not(sent):
    with pytest.raises(fv.FVoyagerError):
        raise_through(client.FVoyagerError("NOT_FOUND", "no such file"))
    with pytest.raises(OSError):
        raise_through(FileNotFoundError("x"))
    v = _viewer()
    with pytest.raises(Exception):   # noqa: B017 - raised on purpose, whatever its class
        v.on("no such event", print)
    # A bug in the user's own callback, though the client called it.
    with pytest.raises(ZeroDivisionError):
        reporting._watched(lambda f: f())(lambda: 1 / 0)
    assert sent == []


def test_the_class_says_whether_it_is_a_bug(sent, monkeypatch):
    assert not fv.FVoyagerError.reportable
    v = _viewer()
    monkeypatch.setattr(client.Viewer, "_call", lambda self, request, **_: (client.pb.Reply(), [b"extra"]))
    with pytest.raises(client.ReplyFormatError):   # raised on purpose, but still a bug
        v.call_plugin("p", "m")
    assert [e["exception"]["values"][0]["type"] for e in sent] == ["ReplyFormatError"]

    class Theirs(Exception):   # someone else's class is not asked
        reportable = True

    with pytest.raises(Theirs):
        raise_through(Theirs("x"))
    assert len(sent) == 1


def raise_through(error):
    def function():
        raise error

    reporting._watched(function)()


def test_scrub():
    assert reporting._scrub("cannot open '/data/n 1/a.fits': bad") == "cannot open <...>: bad"
    assert reporting._scrub("flat.fits has 3 HDUs") == "<...> has 3 HDUs"
    assert reporting._scrub("index 5 is out of bounds for size 3.5") == "index 5 is out of bounds for size 3.5"


def test_leaves_the_program_alone(sent):
    assert not sentry_sdk.get_client().is_active()   # no global Sentry was set up
    assert client.Viewer.show.__name__ == "show"
    wrapped = client.Viewer.show
    reporting.disable()
    assert client.Viewer.show is wrapped.__wrapped__


def test_environment_variable_without_a_dsn():
    env = {**os.environ, "FVOYAGER_REPORTS_SEND": "yes"}
    code = "import fvoyager.reporting as r; print(r.enabled())"
    out = subprocess.run([sys.executable, "-c", code], env=env, capture_output=True, text=True, check=True,
                         cwd=Path(fv.__file__).parents[1])
    assert out.stdout.strip() == "False" and out.stderr == ""
