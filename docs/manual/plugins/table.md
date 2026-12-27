# Table

Press **T** (Tools ▸ Table). The panel shows tables: FITS ASCII and binary table HDUs, and
HDF5 compound datasets and lists of strings. Pick one in the **HDUs** panel to show it.
Tables in files on a server cannot be shown yet.

- **Large tables** are read as you scroll. *Row* jumps to a row.
- **Columns** can be filtered by name; right-click one ▸ *Show Only Column …*.
- **Copy** the cells selected, or a column's name (right-click).
- **Export…** saves the columns shown as CSV.
- **Plot…**, or right-click ▸ *Plot Column …*, plots a column in the
  [Plot panel](plot.md). *FFT of Column …* sends it to the [FFT panel](fft.md). Both need
  a column with one number in each row.

From Python, `viewer.table(["RA", "DEC"], stop=1000)` returns columns of the table shown.
