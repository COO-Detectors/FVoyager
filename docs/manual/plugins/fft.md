# FFT

Press **F** (Tools ▸ FFT). The panel shows the Fourier transform, power spectral density
or autocorrelation of an image, or of 1-D data.

```{figure} ../../images/fft.png
:alt: The FFT panel with the power spectral density of a flat field

The power spectral density of a flat field, averaged over segments. It falls towards
high frequencies, away from the centre, because neighbouring pixels are alike.
```

**What to transform:**

- **In 2-D:** the *Whole image*, the *Visible area* or an ROI, on the image's pixel
  grid. Gaps and NaN are filled with the mean.
- **In 1-D:** a cut line's profile, a histogram, a table column or the overscan profile.
  *FFT of …* in the right-click menus of those panels does the same. The data have to be
  equally spaced; if they are not, the panel says so.

**What to show:** *Magnitude & phase* (at first), *Real & imaginary*, or the
[power spectral density or autocorrelation](#power-spectral-density-and-autocorrelation).
Zero frequency is in the centre of an image; 1-D plots run from 0 up. Untick *Phase* (or
*Imaginary*) to give the other the whole panel.

**Options:**

- *Subtract mean* (on at first) and a Hann or Hamming *Window* reduce the spike at zero
  frequency and the leakage from the edges.
- *Log* gives 1-D magnitudes and powers a logarithmic axis.
- *Auto update* follows the data, ROI or line as they change. With it off, press
  *Update*.

**In the main window:** 2-D results are also targets, `fft.magnitude` and `fft.phase` (or
`fft.real` and `fft.imag`). *Show … in Viewer* puts one there, with the usual levels and
tools; its header gives the frequency axes in cycles per pixel. The panel's own images pan
and zoom like the main one. While the main window shows such a spectrum, the panel goes on
transforming the image shown before it.

An area over 64 million pixels, such as a large mosaic's *Whole image*, is refused, and
the panel says why. Use the *Visible area* or an ROI, or show one layer.

## Power spectral density and autocorrelation

*Power spectral density* shows the noise power at each frequency, in the
data's units² per (cycle/pixel)² for an image, or per cycle per unit of the
x axis for a cut line, histogram or table column. It is two-sided and scaled
so that its integral over all frequencies is the variance, so regions of
different sizes can be compared. Pixels without data do not lower it.

*Autocorrelation* shows how alike pixels a given *lag* apart are, for
example the correlation between neighbouring pixels of a flat field. It is the
Fourier transform of the power spectral density, made so that opposite edges
of the area do not meet: each value is the mean over the pairs of pixels that
far apart, up to half the area's size. It is 1 at lag 0; untick *Divide by lag 0* for the
autocovariance in the data's units², whose value at lag 0 is the variance.
The image's levels leave lag 0 out, which would hide the rest.

One spectrum of the whole area is as noisy as it is detailed: a longer
one has more frequencies, not less noise. Averaging the spectra of shorter
segments trades the detail for less noise, in one dimension and in two:

| Method | Segments |
|---|---|
| *One periodogram* | None: one spectrum of everything |
| *Welch's method* | Overlapping (*Overlap*, 50 % at first), each with the *Window*; choosing it turns on a Hann window if there was none |

For Bartlett's method, which has segments side by side and no window, choose
Welch's method, then *No window* and an *Overlap* of 0 %.

*Segment length* is the number of samples along each axis: longer segments resolve
finer frequencies, shorter ones average more. What is left at the far edges
after the last whole segment is not used. *Subtract mean* removes each
segment's own mean, so slow gradients count less with shorter segments.
Averages have no limit on the size of the area; one autocorrelation takes up to
about 28 million pixels.

*Mean of segments* is the usual average. *Median of segments* is hardly moved
by a few segments with something bright in them, such as a cosmic ray or a
star. The power of noise scatters with a long tail to high values, so its
median is below its mean (0.69 of it with many segments); the median is
divided by the ratio expected for the number of segments, as SciPy's
`welch` does (Allen et al. 2012, *Phys. Rev. D* 85, 122006, Appendix B,
[arXiv:gr-qc/0509116](https://arxiv.org/abs/gr-qc/0509116)). This is right for noise. A steady
pattern, which has the same power in every segment, comes out up to 1.44
times too high. Segments with data in less than half their pixels are left out
of the median, which keeps every segment's spectrum in memory and refuses more than
1 GiB of them.

For a target on a server these are computed there, and only the result is sent.
The targets are `fft.psd` and `fft.autocorrelation`.
