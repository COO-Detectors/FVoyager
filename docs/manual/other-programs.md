# Other programs (SAMP)

FVoyager can exchange images and sky positions with ds9, TOPCAT, Aladin,
astropy and other astronomy programs on the same computer. They find each
other through SAMP, the Virtual Observatory's messaging, by way of a small
program called a hub.

## Connecting

Choose File ▸ Other Programs ▸ *Connect (SAMP)*. The choice is remembered, and is
also in File ▸ Settings, under *General* (`samp.enabled`). It is off at first,
because while it is on, **any program connected to the hub can open files in your
viewer**.

FVoyager does not start a hub itself: ds9 and TOPCAT each have one. The line
under *Connect* says whether a hub was found. FVoyager keeps looking, so it does
not matter which program starts first, and it joins again if the hub is closed
and another started.

## Images

- **Sending:** File ▸ Other Programs ▸ *Send Image to* lists the programs that take
  images. They get what the current view shows. If that is the first image of a FITS
  file, whole and unchanged, they get the file itself; otherwise a FITS copy of the
  visible images, as [Image Data…](exporting-data.md) would write it. Copies
  are deleted when FVoyager closes.
- **Receiving:** an image another program sends opens as a new target, as if you had
  opened the file. Your other targets stay.

A mosaic is sent as one file with an extension for each image, and many
programs show only the first. Images held on a server cannot be sent.

Only files on this computer are opened: an image sent as a web address
(`http://…`) is refused, and the program that sent it is told why.

## Sky positions

- **Sending:** put the cursor on a point of the image and press Ctrl+Shift+P. Programs
  that follow positions go there. Chosen from the menu (*Send Position to All*), it
  sends the centre of the view.
- **Receiving:** the current view is centred on the position, with a cross on it for a
  few seconds. If the position is outside the image, the view stays as it is and the
  status bar says so.

Both need an image with world coordinates in right ascension and declination (ICRS or
FK5 J2000), and work on the current view.

Tables are not exchanged yet.
