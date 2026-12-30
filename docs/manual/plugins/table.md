# Table

Press **T** (Tools ▸ Table). The panel shows tables: FITS ASCII and binary table HDUs, and
HDF5 compound datasets and lists of strings. Pick one in the **HDUs** panel to show it.
Tables in files on a server cannot be shown yet.

Plugins can offer tables too, such as a list of events. When there are any, a list at the
top left chooses between them and the table of the file.

- **Large tables** are read as you scroll. *Row* jumps to a row.
- **Columns** can be filtered by name; right-click one ▸ *Show Only Column …*.
- **Copy** the cells selected, or a column's name (right-click).
- **Export…** [saves the table](../exporting-data.md), at first with the columns shown, in the
  order shown.
- **Plot…**, or right-click ▸ *Plot Column …*, plots a column in the
  [Plot panel](plot.md). *FFT of Column …* sends it to the [FFT panel](fft.md). Both need
  a column with one number in each row.

From Python, `viewer.table(["RA", "DEC"], stop=1000)` returns columns of the table shown.
`viewer.tables()` lists the tables plugins offer, and `viewer.table(source="…")` reads one by
its id.
