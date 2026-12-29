"""What show() and the colour arguments take, and refuse."""

import warnings

import numpy as np
import pytest

import fvoyager as fv


@pytest.fixture
def viewer(server):
    v = fv.connect(runtime_dir=server, timeout=5)
    yield v
    v.close()


A = np.arange(6 * 8, dtype=np.uint16).reshape(6, 8)


@pytest.mark.parametrize("dtype, shown", [("u2", "f4"), ("i4", "f8"), ("f4", "f4"), (">f8", "f8"), ("c8", "c8")])
def test_masked_pixels_are_nan(viewer, dtype, shown):
    a = A.astype(dtype)
    got = viewer.show(np.ma.masked_array(a, mask=A > 40), "m").data()
    assert got.dtype.newbyteorder("=") == np.dtype(shown)
    np.testing.assert_array_equal(np.isnan(got), A > 40)
    np.testing.assert_array_equal(got[A <= 40], a[A <= 40])


def test_nothing_masked_keeps_the_type(viewer):
    got = viewer.show(np.ma.masked_array(A), "m").data()
    assert got.dtype == A.dtype
    np.testing.assert_array_equal(got, A)


@pytest.mark.parametrize("kind", [list, tuple])
def test_a_list_of_arrays_is_a_mosaic(viewer, kind):
    got = viewer.show(kind([A, A[:3] + 1]), "l", metadata={"GAIN": 2}).data()
    assert list(got) == ["0", "1"]
    np.testing.assert_array_equal(got["1"], A[:3] + 1)
    assert viewer.frame("l").header("1") == [("GAIN", "2", "")]
    assert viewer.show(np.stack([A, A]), "cube").data().shape == (2, 6, 8)
    assert viewer.show([[1, 2], [3, 4]], "nested").data().shape == (2, 2)
    assert viewer.show([A[0], A[1]], "rows").data().shape == (2, 8)


def test_metadata_and_origin_of_a_dict(viewer):
    t = viewer.show({"a": A, "b": A}, "d", metadata={"GAIN": 2}, origin="upper")
    assert t.header() == {"a": [("GAIN", "2", "")], "b": [("GAIN", "2", "")]}
    np.testing.assert_array_equal(t.data("b"), A[::-1])


def test_layers_have_their_own(viewer):
    for data in (fv.Layer(A, "a"), [fv.Layer(A, "a")]):
        with pytest.raises(ValueError, match="origin= does not apply"):
            viewer.show(data, "x", origin="upper")
        with pytest.raises(ValueError, match="metadata= does not apply"):
            viewer.stream(data, "x", metadata={"GAIN": 2})
    with pytest.raises(TypeError, match="not both"):
        viewer.show([fv.Layer(A, "a"), A], "x")


def test_colour_images_are_warned_about(viewer):
    with pytest.warns(UserWarning, match="50 planes of 60 x 3 pixels") as got:
        viewer.show(np.zeros((50, 60, 3), np.uint8), "rgb")
    assert got[0].filename == __file__
    with warnings.catch_warnings():
        warnings.simplefilter("error")
        viewer.show(np.zeros((3, 50, 60), np.uint8), "planes")


def test_colours():
    def color(c):
        return fv.Region.circle("c", 0, 0, 1, color=c).color

    assert color("red") == color("#FF0000") == color((255, 0, 0)) == color(np.array([255, 0, 0])) == (255, 0, 0, 255)
    assert color((1, 2, 3, 4)) == (1, 2, 3, 4)
    for bad in ("rde", "#ff00", (1.0, 0, 0, 1.0), (1, 2), (0, 0, 256)):
        with pytest.raises(ValueError, match="colour"):
            color(bad)
    r = fv.Region.circle("c", 0, 0, 1, color="red", fill=True)
    assert r.fill == (255, 0, 0, 64)
    assert fv.Region.circle("c", 0, 0, 1, fill="blue").fill == (0, 0, 255, 64)


def test_colours_of_regions_and_rois(viewer):
    t = viewer.show(A, "a")
    r = fv.Region.circle("c", 3, 3, 1)
    r.color, r.fill = "red", "blue"             # set later
    t.add_regions(r)
    back = next(x for x in t.regions() if x.name == "c")
    assert back.color == (255, 0, 0, 255) and back.fill == (0, 0, 255, 64)

    roi = t.add_roi(1, 3, 1, 3, "r", color="orange", fill="blue")     # "blue" has 4 letters, as RGBA has 4 values
    assert roi.region().color == (255, 165, 0, 255) and roi.region().fill == (0, 0, 255, 64)
    roi.set_style(color="green")                 # the default region colour, but asked for
    assert roi.region().color[:3] == (0, 255, 0)
    assert t.add_roi(1, 3, 1, 3, "g", color="green").region().color[:3] == (0, 255, 0)
    roi.set_style(fill=(1, 2, 3, 4))             # its own opacity
    assert roi.region().fill == (1, 2, 3, 4)
