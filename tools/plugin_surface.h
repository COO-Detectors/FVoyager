// What a plugin may rely on: the headers tools/plugin_api.py compares
// between versions, with the headers of ours that they include. The same
// headers are described in docs/developer/plugin-api.md and core-api.md;
// others may change at any time. Not part of any build.
//
// Public only for the viewer itself, and so left out of the comparison:
//   not for plugins: fv::ui::PluginHost::Backend
//   not for plugins: fv::ui::PluginHost::PluginHost
//   not for plugins: fv::ui::PluginHost::setImageView
//   not for plugins: fv::ui::PluginHost::snapshotTools
//   not for plugins: fv::ui::PluginHost::clearSnapshots
//   not for plugins: fv::ui::PluginHost::callRemote
//   not for plugins: fv::ui::PluginHost::notifyRoisChanged
//   not for plugins: fv::ui::PluginHost::notifyTargetsChanged
//   not for plugins: fv::ui::PluginHost::notifyTargetRenamed
//   not for plugins: fv::ui::PluginHost::notifyFileChanged
//   not for plugins: fv::ui::PluginHost::notifyEntrySelected
//   not for plugins: fv::ui::PluginHost::notifyShownEntryChanged
//   not for plugins: fv::ui::PluginHost::registerPlugin
//   not for plugins: fv::ui::PluginHost::setPluginList

// The plugin SDK
#include "fv/ui/plugin/CanvasTool.h"
#include "fv/ui/plugin/ImageSplitter.h"
#include "fv/ui/plugin/LatestTask.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"
#include "fv/ui/plugin/PluginSettings.h"
#include "fv/ui/RemoteReply.h"
#include "fv/ui/SeriesPlot.h"

// Widgets that the bundled plugins' panels share
#include "fv/ui/CurveList.h"
#include "fv/ui/ExpressionEdit.h"
#include "fv/ui/FitWidgets.h"
#include "fv/ui/PlotNavigator.h"
#include "fv/ui/PlotRange.h"
#include "fv/ui/TargetPicker.h"

// The core types that plugins use
#include "fv/core/Analysis.h"
#include "fv/core/ColorMapFile.h"
#include "fv/core/ColorMap.h"
#include "fv/core/ColorMapLibrary.h"
#include "fv/core/CurveFit.h"
#include "fv/core/Display.h"
#include "fv/core/Error.h"
#include "fv/core/Fit.h"
#include "fv/core/Fourier.h"
#include "fv/core/Frame.h"
#include "fv/core/Geometry.h"
#include "fv/core/ImageDocument.h"
#include "fv/core/io/DataFormat.h"
#include "fv/core/io/DataSource.h"
#include "fv/core/io/FormatPlugin.h"
#include "fv/core/ImageMath.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/ImageSplit.h"
#include "fv/core/io/HeaderSections.h"
#include "fv/core/Layout.h"
#include "fv/core/Metadata.h"
#include "fv/core/io/Mosaic.h"
#include "fv/core/Overscan.h"
#include "fv/core/Profile.h"
#include "fv/core/ProfileLayout.h"
#include "fv/core/Region.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/core/Roi.h"
#include "fv/core/Series.h"
#include "fv/core/Table.h"
#include "fv/core/Trim.h"
#include "fv/core/Wcs.h"
#include "fv/core/World.h"
