# Histogram

Press **H** (Tools ▸ Histogram). The panel plots how often each pixel value occurs, in
the whole image, the visible area, any ROI or each layer, such as every amplifier of a
mosaic.

```{figure} ../../images/histogram.png
:alt: Density histograms of two ROIs over one another

Histograms of two ROIs of different sizes, as densities so that they can be compared.
```

Tick those to plot in the list; at first it is the whole image. They follow the image,
plane, levels, view and ROIs as these change.

**Bins:**

| Choice | Bins |
|---|---|
| *Auto* | By a rule: Freedman–Diaconis (at first), Scott, Doane, Entropy, Sturges, Rice or √N. Hover over each for when it suits |
| *One per integer* | One centred on each integer, to inspect individual pixel values |
| *Fixed count*, *Fixed width* | As you type |

Integer and fixed-width bins are merged into whole multiples if there would be more
than 100,000 of them; the line below the plot says so. The *Entropy* rule follows Watts
& Crow, [arXiv:2210.02848](https://arxiv.org/abs/2210.02848): the bin width is
e^h/n^(1/M), from the data's differential entropy h, in whole steps for integer data.
*M* is set beside it (2 at first): below 2 Poisson noise shows, above 3 the shape is
lost.

**Range:** the *Data range*, the *Display levels* (marked by dashed lines) or *Manual*.

**Counts:** *Log* (on at first) gives a logarithmic axis, *Cumulative* running totals,
and *Density* makes areas of different sizes comparable (see [below](#density)).
*Same Bins* counts all the histograms plotted in the same bins
(see [below](#same-bins)).

**Copy** puts the histograms plotted on the clipboard as tab-separated text, and
**Export…** [saves them](../exporting-data.md); with none ticked, they take the selected one.

## The list of histograms

- **Select** one to have it described below the plot and fitted; Python and
  the FFT's *Selected histogram* use it too. One that is selected but not
  ticked is described, but not plotted. For several at once and *Grey Others*,
  see [Selecting curves](index.md#selecting-curves).
- **Colour:** an ROI's histogram has the colour the ROI is drawn in.
  Double-click a name, or right-click ▸ *Colour…*, to change both. The whole
  image and the visible area have colours of their own. The Fit dialog draws
  the histogram the same way.
- **Per Layer** lists and plots a histogram of each visible layer, for example
  of every amplifier. Each counts all the pixels its layer shows. It is greyed
  out if there is only one layer: open a file's HDUs together, as a mosaic, to
  have several.
- **Delete** takes the selected ROIs' and layers' histograms off the list. The
  ROIs themselves stay; right-click ▸ *List Deleted* brings the histograms
  back. The whole image and the visible area are always listed.
- **Bins** are chosen by the same rule for each histogram, but from its own
  pixels, so the automatic rules give a small ROI wider bins, and more counts
  in each, than the whole image has. To compare histograms, tick *Density*, or
  *Same Bins*.

## Histograms of other targets

The histograms follow the view at first: they are of the image it shows. To
keep one on an image, or to compare several, select it and tick the targets in
*On: …* above the list. Each ticked target gets a histogram of its own in the
list, whatever the view shows; the *Measured On* column names its target.
Ticking the first one takes the histogram that follows the view off the plot;
tick that again to have both.

- **An ROI** keeps its pixel coordinates in every target. It still belongs to
  the target it was drawn on, and is outlined only there. Moving it changes
  all its histograms.
- **New pixels** in a target change its histogram, even if no view shows it.
- **A closed target** leaves its last histogram, marked *(closed)*.
- **Delete**, or unticking the target, takes one off the list.

## Density

Tick *Density* to compare areas of different sizes. Each histogram is divided
by its number of pixels and by its bin width, so areas with the same
distribution of values have the same height, whatever their size and bins. The
pixels outside the range are counted too, so changing the range does not
change the height. With *Cumulative*, the curve is the fraction of pixels up
to each value, ending at 1 if none lie above the range.

A fit is still made to the counts, and its curve is drawn to match. *Copy* and
*Export…* add the densities beside the counts. The Plot and FFT panels get what
is plotted: densities while this is ticked.

## Same bins

Tick *Same Bins* to compare counts bin by bin. All the histograms plotted then
have the same edges, from the lowest to the highest value of any of them, and
bins as narrow as the narrowest that any would have alone. The bins of small
ROIs are then narrower than suits them, so they look noisier.

- *Fixed count* gives that number of bins over the whole range.
- **Moving an ROI** keeps the bins as they are until you let go.
- **Very different values,** such as a raw image and its corrected copy, can
  need more than 100,000 bins. They are then made wider, and the line below the
  plot says so; a *Manual* range gives narrower ones.
- Counts still depend on the number of pixels: tick *Density* as well to
  compare areas of different sizes.
- One that is not plotted, or whose target is closed, keeps its own bins.

## Fitting

*Fit…* opens the Fit dialog, which fits a model to the selected histogram: for
example a Gaussian to a bias frame, whose σ is the read noise in ADU (or
σ/√2 of a bias difference). A cumulative histogram cannot be fitted: untick
*Cumulative* first.

- **Model:** Gaussian, Gaussian on a constant or a sloped background, two
  Gaussians, Poisson (for whole-number data), Poisson ⊗ Gaussian (photon
  counting: offset, gain per photon, read noise and mean photons),
  gamma, log-normal and Lorentzian. A peak's *area* is the number of
  pixels under it.
- **Statistic:** *Poisson likelihood* (the default, right for any counts,
  including the few in a peak's tails) or *Least squares (χ²)*.
  *Integrate bins* integrates the model over each bin, which matters when
  bins are wide compared with the peak.
- **Range:** type it, or click *Pick Range* and then click either side of
  the peak, on the dialog's plot or the panel's (Escape or a right click
  cancels). Drag the range's edges to adjust it. *Levels* uses the
  display levels; *All* (or empty fields) fits every bin.
- **Parameters:** for each one, a *Start* value (empty: guessed from the
  data), *Fixed* to hold it there, and *Lower* and *Upper* bounds (empty:
  the model's own, such as σ > 0). *Guess* fills the start values from the
  data, *Use Results* copies the last fit's results into them to refine
  it, *Reset* clears them.
- **Fit** fits; *Auto refit* fits again whenever the histogram or the
  settings change, for example as an ROI is moved or another HDU shown.
  The dialog's plot shows the bins around the range, the start (dashed)
  and the fit, with the residuals (n − m)/√m below. The residuals follow
  the plot's zoom sideways; on their own, right-drag up and down (or the
  wheel) zooms them vertically, left-drag scrolls, and a double-click goes
  back to the automatic scale, symmetric about 0. Drag the divider to
  give them more room.
- **Several fits:** see [below](#several-fits-on-one-histogram).
- **Results:** each parameter's value and 1σ error, the statistic per
  degree of freedom (D/ndf for the Poisson likelihood, χ²/ndf, both near 1
  for a good fit), the iterations and derived values such as the FWHM.
  *Copy* puts them on the clipboard as tab-separated text; *Export…*
  [saves them](../exporting-data.md), or the *Fitted bins*: each bin's count, model and residual.

The fit is drawn in red on the panel's plot, with its range shaded, and
summarised below it, until *Clear Fits*. For all the histograms plotted at once,
see [Fit All](#fit-all). From Python,
`viewer.histogram(fit="gauss", fit_range=(lo, hi), params=...)` fits and
returns the result, and `viewer.fit_models()` lists the models (see the
Python guide). The model, statistic and options
are kept as preferences; the range and parameters are also remembered with
each file.

### Several fits on one histogram

A histogram with several peaks, such as the Kα and Kβ lines of an Fe-55
exposure, can have a fit for each. They are listed at the top right of the Fit
dialog, each with its own model, statistic, range and parameters:

1. Set up the first fit, with its range around one peak, and click *Fit*.
2. Click *Add*. The new fit starts with the settings of the first: move its
   range to the next peak and click *Fit* again.
3. Double-click a name to change it, for example to "Kα".

- **Click a fit** to see its results and change its settings. *Fit*, *Guess* and
  the other controls are about that one.
- **Tick a fit** to fit and draw it; untick it to take it off the plots.
- *Remove* and *Colour…* are about the fit chosen. The last one cannot be
  removed.
- **Both plots** show every ticked fit in its colour, with its name; the
  residuals too. Only the range of the fit chosen is shaded. A line for each fit
  is below the panel's plot.
- *Copy* and *Export…* include every ticked fit.
- The list is remembered with each file. A file without one starts with the
  list last used.

Each fit is made by itself: peaks that overlap are better fitted by one model
with both, such as *Two Gaussians*.

## Fit All

*Fit All* fits every histogram plotted and lists the results in a table, one row
each. For the read noise of every amplifier from one bias frame:

1. Open the file as a mosaic and tick *Per Layer*.
2. Untick *Whole image* in the list.
3. Click *Fit All*. With a Gaussian, the σ column is the read noise, in the
   image's units (ADU).

- **Model, statistic, range and parameters** are those of the Fit dialog;
  *Fit Settings…* opens it. The start values are guessed from each histogram,
  so only *Fixed* values and bounds are used from its table. A range applies to
  all of them: leave it empty if their peaks are at different values.
- **Hot pixels and gradients** widen a Gaussian fitted to every bin. The
  statistic per degree of freedom (D/ndf or χ²/ndf) is then well above 1. Set a
  range close around the peak, or choose *Least squares*: a few pixels far
  from the peak pull the Poisson likelihood much more.
- **With several fits** in the Fit dialog, each histogram has a row for each of
  them, such as Kα and Kβ of every amplifier. All are made, ticked or not.
- **Click a heading** to sort by it, and a row to select its histogram
  and fit.
- **Auto refit** keeps the table up to date while it is open: with the image,
  and with what is ticked. Otherwise click *Fit Again*.
- The fits are drawn over the histograms until the table is closed.
- *Copy* and *Export…* give the values and their errors in full.

From Python, `viewer.fit_histograms("gauss")` returns the same.
