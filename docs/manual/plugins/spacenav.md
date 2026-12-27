# SpaceNavigator

A 3Dconnexion 6-DoF mouse pans and zooms the image under the pointer: the main one, or
for example one in the FFT panel.

| Do this | For |
|---|---|
| Push the cap sideways, forward or back | Panning; the further, the faster |
| Lift it, or press it down | Zooming out, or in |
| Left button | Fitting the image |
| Right button | Zooming to 1:1 |

Tools ▸ SpaceNavigator opens its panel, which shows the live axes and sets the speeds,
dead zone, tilt-to-pan, twist to zoom, directions and buttons. *Move the image* has the
image follow the cap, not the view. The settings are saved between runs.

From Python: `call_plugin("spacenav", "get")` and
`call_plugin("spacenav", "set", pan_speed=2, …)`.

## Linux and macOS

The device is read through [spacenavd](http://spacenav.sourceforge.net), which has to be
running; libspnav and X11 are not needed. FVoyager connects to its socket
(`/var/run/spnav.sock`, or `FV_SPNAV_SOCKET`, or *Socket* in the panel) and reconnects if
it is restarted.

The cap works only while FVoyager is in front, unless you untick *Only while FVoyager is
active*.

## Windows

The device is read directly, so 3Dconnexion's driver is not needed. It works only while
FVoyager is in front.

If the driver, 3DxWare, is running too, both would act on the cap, and the panel says so.
Do one of these:

- With FVoyager in front, open the 3Dconnexion settings, which show FVoyager's own profile,
  and turn off pan/zoom and rotation there.
- Untick *Read the device directly* in the panel, to leave the device to 3DxWare.
