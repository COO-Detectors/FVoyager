# Plot

Press **P** (Tools ▸ Plot). Plots 1-D data from the other panels and from
tables, several curves over one another. The list beside the plot has a
section for each kind; tick a curve to show it.

**What the other panels plot** is listed by itself, in italics and not
ticked, once it exists. The Plot panel never makes any of it: draw the cut
line, or open the Histogram or Overscan panel, first. Until then the list is
empty.

- *Cut lines:* each line's profile.
- *Histogram:* each histogram the panel has made, with its bins and range:
  counts, or densities while *Density* is ticked.
- *Overscan:* the overscan profile of the layer chosen in the
  [Overscan panel](overscan.md): the median or mean of the overscan pixels in
  each row (or column), as measured, before a constant or polynomial is
  fitted to it.
- *Tables:* the column of the current cell in the [Table panel](table.md).

Once ticked, these follow their panel, also while that is closed: they change
with the image, the line or the settings. *Keep Copy* adds the selected curves
again as they are now, to compare them with later ones.

**Table plots:** click *Plot…* in the Table panel, or right-click a column ▸
*Plot Column …*. Choose the column to plot, what to plot it against (the row
number or another column), and the columns that hold its errors, if there are
any. These stay as they are when another table is shown.

**Fit…** fits a function to the selected curve; see [Fitting](#fitting-a-curve).

- **The list:** double-click a curve to rename it; clear the name to have its
  own back. *Remove* (Delete) takes table plots and copies off the list; what
  another panel plots can only be unticked. *Colour…* and the style apply to
  the selected curves; for several at once and *Grey Others*, see
  [Selecting curves](index.md#selecting-curves). Click a section's arrow to
  fold it away.
- **Style:** *Automatic* draws a line for equally spaced data, points for
  one column against another and steps for a histogram; or choose *Line*,
  *Points*, *Line and points* or *Steps*. A line joins points in the
  table's order.
- **Log x**, **Log y:** logarithmic axes. Points at or below zero cannot be
  shown on them; the line below the plot says how many there are.
- **Reading values:** the curve's name and the values of the point under the
  mouse are given below the plot.
- **Copy** puts the curves shown on the clipboard as tab-separated text,
  **Export…** [saves them](../exporting-data.md): one row for each point, with the
  curve's name when there are several.

(fitting-a-curve)=
## Fitting

Select a curve and click *Fit…*. The Fit window shows the curve, the fits made
to it and their residuals. To fit a straight line, just click *Fit*.

To compare several functions, click *Add* for each and choose another function
or range. They are drawn together, in the window and in the Plot panel; untick
one in the list to hide it. The panel gives the results below its plot, and
its list has the fits in a section of their own, *Fits*: tick one to draw it,
select it to change its colour, remove it, or have *Fit…* open it. A fit is
grey in the list while its curve is not shown, as it is not drawn then. Fits
stay with their curve until it is removed or FVoyager is closed.

- **Function:** a straight line, quadratic, cubic, exponential, power law,
  Gaussian, Lorentzian or blurred edge; or *Formula*, to type your own.
- **Formulas** are in `x`, and every other name is a parameter to fit:
  `a + b*x + c*exp(-x/tau)`. They are written as in
  [Image Math](../image-math.md), with `**` for powers. *Save…* keeps one
  under a name, in the list of functions, also for the next time FVoyager is
  run; *Forget* takes it off.
- **Start values:** the dashed line is where the fit starts. The ready-made
  functions find good start values themselves. In a formula, those it is not
  linear in (`tau` above) start at 1 unless you type a value in the table. If a
  fit ends far from the points, type values that bring the dashed line near
  them.
- **Parameters:** *Fixed* holds one at its start value; *Lower* and *Upper*
  limit it. *Guess* fills in the start values, *Use Results* copies the last
  results there, and *Reset* clears the table.
- **Range:** type it, or click *Pick* and then either side of the points on
  the plot. Drag its edges to adjust it. *All* fits every point.
- **Leaving out points:** Ctrl+click a point on the plot, and again to take it
  back; *Include All* takes them all back. This is for table plots and copies:
  the points of a curve that follows its panel change, so use *Keep Copy* first.
- **Resist outliers** makes points far from the curve count for less.
- **Auto refit** fits again whenever the points or the settings change, for
  example as a cut line is dragged.

**Errors.** If the curve has errors, on y or on both axes, each point counts
according to them and *χ²/ndf* says how good the fit is: near 1 if the function
is right and the errors are too. Without them every point counts the same, and
the errors of the parameters come from the points' scatter about the curve.
That takes the function to be right, so compare the scatter and the residuals
instead. A cut line has no errors.

**Residuals** are each point less the curve, in units of its error if there is
one. The scale suits the fit chosen in the list. The plot follows the one above it sideways; the wheel or a right-drag
zooms it vertically, a left-drag scrolls, and a double-click resets it.

If the points cannot tell some parameters apart, as `a` and `b` in `a*b*x`,
the results name them and their errors are *unknown*.

*Copy* puts the results of all the curve's fits on the clipboard. *Export…*
[saves them](../exporting-data.md), or the *Fitted points*: the model and
residual at each point for the fit chosen. *Copy* and *Export…* in the Plot
panel give the curves without their fits.

From Python, `viewer.fit_curve()` fits any arrays the same way; see the
[Python guide](../../python/guide.md). For the peaks of a histogram use the
[Histogram panel's own fits](histogram.md#fitting), which count pixels properly.

## Good to know

Zooming is as in [the other plots](index.md#zooming-the-plots). Curves too long
for the screen are thinned so that the lowest and highest values stay visible.
Error bars are left out for curves of more than 20,000 points, and only the
first 16,777,216 rows of a table are plotted. Ticks, table plots, copies
and fits are not kept when FVoyager is closed.
