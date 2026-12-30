# Core API reference

Types from `fvcore` (`fv/core/`) that plugins and tools use: the data model,
regions, display settings, world coordinates, analyses, layouts and
instrument profiles. It needs only Qt Core.

## Images, frames and layers

```{doxygenfile} ImageDocument.h
```

```{doxygenfile} ImagePlane.h
```

```{doxygenfile} Frame.h
```

```{doxygenfile} Geometry.h
```

```{doxygenfile} Metadata.h
```

## Errors

```{doxygenfile} Error.h
```

## Regions, ROIs and trims

```{doxygenfile} Region.h
```

```{doxygenfile} Roi.h
```

```{doxygenfile} Trim.h
```

## Display and colour maps

```{doxygenfile} Display.h
```

```{doxygenfile} ColorMap.h
```

```{doxygenfile} ColorMapFile.h
```

```{doxygenfile} ColorMapLibrary.h
```

## World coordinates

```{doxygenfile} World.h
```

```{doxygenfile} Wcs.h
```

## Analyses

```{doxygenfile} Analysis.h
```

```{doxygenfile} Fourier.h
```

```{doxygenfile} Overscan.h
```

```{doxygenfile} Fit.h
```

```{doxygenfile} CurveFit.h
```

```{doxygenfile} ImageMath.h
```

```{doxygenfile} ImageSplit.h
```

```{doxygenfile} Series.h
```

```{doxygenfile} Table.h
```

## Files, layouts and profiles

```{doxygenfile} DataSource.h
```

```{doxygenfile} DataFormat.h
```

```{doxygenfile} FormatPlugin.h
```

```{doxygenfile} MosaicFile.h
```

```{doxygenfile} Mosaic.h
```

```{doxygenfile} HeaderSections.h
```

```{doxygenfile} Layout.h
```

```{doxygenfile} Profile.h
```

```{doxygenfile} ProfileLayout.h
```

## Methods for Python

What a plugin's remote methods return and throw (`PluginResult`,
`RemoteError`), and the commands that show targets (`ShowCommand`,
`DisplayCommand`).

```{doxygenfile} RemoteApi.h
```
