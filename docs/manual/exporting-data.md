# Exporting data

File ▸ Export ▸ *Data…* saves what the panels show as tables: cut lines,
histograms, curves, fits, ROI statistics and tables. The *Export…* button of each
panel opens the same dialog with that panel's data ticked.

1. Tick what to save. The dialog lists only what there is now, for example
   fits once a curve has been fitted.
2. Select a table to see its columns, and untick those you do not want.
3. Choose a format, then *Save As…*.

| Format | Ending | Units | Several tables in one file |
|---|---|---|---|
| CSV | `.csv` | in some column names | no |
| Tab-separated text | `.tsv` | in some column names | no |
| ECSV, read by astropy | `.ecsv` | yes | no |
| FITS tables | `.fits` | yes | yes |
| HDF5 | `.h5` | yes | yes |
| NumPy | `.npy` | no | no |

- **Notes:** some tables say where their data are from, such as the image and
  plane of a histogram. In CSV and tab-separated text they come first, in lines
  starting with `#`; untick *Notes at the top* for programs that cannot read such
  lines. ECSV, FITS and HDF5 have a place for them; `.npy` leaves them out.
- **HDF5:** each table is one dataset with a named field for each column, which h5py
  and `pandas.DataFrame(file["Profiles"][()])` read.
- **Columns a format cannot hold** are greyed out; hover over one for the reason.
- **Your files:** a file open in FVoyager is never written over, and if saving
  fails, a file that was there stays as it was.

The format, and whether to write notes, are remembered.

## What there is to save

| From | Tables |
|---|---|
| [Cut lines](plugins/cut-lines.md) | the profiles plotted |
| [Histogram](plugins/histogram.md) | the histograms plotted; the results of the fits, and each fitted bin; the table of *Fit All* |
| [Plot](plugins/plot.md) | the curves shown; the results of the fits, and the fitted points |
| [Table](plugins/table.md) | the table shown, and those that plugins offer |
| [ROIs](regions-and-rois.md) | each ROI's place, statistics and the source in it (right-click the ROIs panel ▸ *Export…*) |

An ROI's `x_min`, `x_max`, `y_min` and `y_max` are its edges, so a rectangle of whole
pixels has them at half integers.

*Copy* in a panel puts its data on the clipboard as tab-separated text. To save the image itself,
see [Saving images](opening-data.md#saving-images) and
[Exporting the image](canvas.md#exporting-the-image).
