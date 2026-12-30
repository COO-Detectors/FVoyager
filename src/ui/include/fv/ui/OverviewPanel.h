#pragma once
// The whole image small, with the area an ImageView shows outlined: to see
// where one is when zoomed in, and to move there.

#include "fv/ui/export.h"

#include <QPointF>
#include <QPointer>
#include <QRectF>
#include <QWidget>

namespace fv::ui {

class CanvasView;
class ImageView;

/// Follows one image view: its layers, levels, colours and orientation, drawn
/// from the same tiles (coarse ones, so a server's image costs little).
///
///  - Drag the outline to pan; a press outside it centres the view there first.
///  - The wheel zooms the view about its centre; a double-click fits it.
///
/// Does nothing while hidden.
class FV_UI_EXPORT OverviewPanel : public QWidget {
    Q_OBJECT

public:
    explicit OverviewPanel(QWidget* parent = nullptr);

    /// The view to follow; nullptr: none (empty).
    void setView(ImageView* view);
    ImageView* view() const { return view_; }

    /// The small canvas (for tests).
    CanvasView* canvas() const { return canvas_; }

    QSize sizeHint() const override { return {220, 220}; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    class Outline;
    /// The followed view's layers and background, fitted.
    void refresh();
    void moveViewTo(QPointF centre);

    QPointer<ImageView> view_;
    CanvasView* canvas_;
    Outline* outline_;
    bool dragging_ = false;
    QPointF grab_;   // from the view's centre to the press, in the frame
};

} // namespace fv::ui
