"""Reading back what was made in the window: ROIs, waiting for one, cut lines."""

import threading
import time

import numpy as np
import pytest

import fvoyager as fv

A = np.arange(20 * 30, dtype=np.float32).reshape(20, 30)


@pytest.fixture
def viewer(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    yield v
    v.close()


@pytest.fixture
def user(server):
    """Another client, for what somebody does in the window meanwhile."""
    v = fv.Viewer(fv.list_viewers(server)[0], timeout=5)
    threads = []

    def later(action):
        def run():
            time.sleep(0.3)
            action(v)
        threads.append(threading.Thread(target=run))
        threads[-1].start()

    yield later
    for t in threads:
        t.join()
    v.close()


def test_rois_are_handles(viewer):
    t = viewer.show(A, "a")
    t.add_roi(1, 3, 2, 4, "r")
    t.set_roi(fv.Region.circle("c", 10, 10, 2.5))
    r, c = viewer.frame().rois()
    assert (r.name, r.shape, r.center, r.size, r.pixels) == ("r", "rectangle", (2, 3), (3, 3), (1, 3, 2, 4))
    assert (c.name, c.shape, c.center) == ("c", "circle", (10, 10))
    np.testing.assert_array_equal(r.data(), A[2:5, 1:4])
    assert c.stats().count == c.mask().sum()
    viewer.show(A + 1000, "b")                          # another target is shown: still those of "a"
    np.testing.assert_array_equal(r.data(), A[2:5, 1:4])
    assert viewer.frame().rois() == []
    with pytest.raises(fv.FVoyagerError, match="no ROI named 'x' .there are: r, c."):
        t.roi("x").region()


def test_wait_for_a_new_roi(viewer, user):
    t = viewer.show(A, "a")
    t.add_roi(1, 3, 2, 4, "old")
    user(lambda v: v.frame("a").add_roi(5, 6, 7, 8, "new"))
    roi = t.wait_for_roi(timeout=10)
    assert (roi.name, roi.pixels) == ("new", (5, 6, 7, 8))


def test_wait_for_a_moved_roi_on_any_target(viewer, user):
    viewer.show(A, "a").add_roi(1, 3, 2, 4, "r")
    viewer.show(A, "b").add_roi(1, 3, 2, 4, "r")

    def act(v):
        v.show(A, "c")
        v.frame("a").roi("r").set_style(color="red")    # not a move
        v.frame("b").roi("r").remove()
        v.frame("b").close()
        v.frame("a").roi("r").move_to(2, 4, 2, 4)

    user(act)
    roi = viewer.frame().wait_for_roi(timeout=10)
    assert (roi.target.name, roi.name, roi.pixels) == ("a", "r", (2, 4, 2, 4))


def test_wait_for_one_target_ignores_others(viewer, user):
    viewer.show(A, "a")
    viewer.show(A, "b")
    user(lambda v: v.frame("b").add_roi(5, 6, 7, 8))
    with pytest.raises(TimeoutError, match="within 1 s"):
        viewer.frame("a").wait_for_roi(timeout=1)
    assert viewer._listeners["*"] == []                 # nothing left behind
    with pytest.raises(fv.FVoyagerError, match="no target named"):
        viewer.frame("nope").wait_for_roi(timeout=1)


def test_cancel_a_subscription(viewer):
    got = []
    keep = viewer.on("regions_changed", lambda e: got.append("keep"))
    end = viewer.on("regions_changed", lambda e: got.append("end"))
    time.sleep(0.3)
    end.cancel()
    end.cancel()
    assert "cancelled" in repr(end) and "cancelled" not in repr(keep)
    viewer.show(A, "a").add_roi(1, 3, 2, 4)
    deadline = time.monotonic() + 5
    while not got and time.monotonic() < deadline:
        time.sleep(0.02)
    assert set(got) == {"keep"}


def test_cut_lines(viewer, monkeypatch):
    """The Cut Lines plugin, which the test server lacks: a reply as it makes."""
    line = {"name": "cut1", "x0": 1, "y0": 2, "x1": 4, "y1": 6, "width": 3, "reduce": "median", "color": "#00dcff",
            "on_image": True, "in_plot": True, "every_layer": True, "color_by_layer": False, "layer": "A",
            "target": "ccd", "closed": False, "targets": [],
            "copies": [{"layer": "B", "target": "ccd", "closed": False, "x0": 11, "y0": 2, "x1": 14, "y1": 6,
                        "in_plot": True}]}
    other = {**line, "name": "cut2", "copies": [], "every_layer": False}
    data = {"cut1.distance": np.arange(6.0), "cut1.value": np.arange(6.0) * 2, "cut1.x": np.linspace(1, 4, 6),
            "cut1.y": np.linspace(2, 6, 6), "cut1.copy0.value": np.arange(6.0) * 3}
    reply = {"plane": 0, "selected": 0, "lines": [line, other]}
    monkeypatch.setattr(viewer, "call_plugin", lambda plugin, method: (reply, data))

    a, b = viewer.cut_lines()
    assert (a.name, a.start, a.end, a.length) == ("cut1", (1, 2), (4, 6), 5)
    assert (a.width, a.reduce, a.color, a.target, a.layer) == (3, "median", (0, 220, 255, 255), "ccd", "A")
    np.testing.assert_array_equal(a.value, np.arange(6.0) * 2)
    (copy,) = a.copies
    assert (copy.name, copy.layer, copy.start) == ("cut1", "B", (11, 2))
    np.testing.assert_array_equal(copy.value, np.arange(6.0) * 3)
    assert b.value.shape == (0,) and b.copies == []     # empty arrays are left out
    assert viewer.cut_line().name == "cut1"             # the selected one
    reply["selected"] = -1
    assert viewer.cut_line().name == "cut2"
    assert viewer.cut_line("cut1").name == "cut1"
    with pytest.raises(fv.FVoyagerError, match="no cut line named 'cut3' .drawn: cut1, cut2."):
        viewer.cut_line("cut3")
    reply["lines"] = []
    assert viewer.cut_lines() == []
    with pytest.raises(fv.FVoyagerError, match="no cut line is drawn"):
        viewer.cut_line()
