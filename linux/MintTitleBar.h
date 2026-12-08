// Defines the Mint window theme, title bar controls, and the shared decoration for Qt
// dialogs.

#pragma once

#include <QApplication>
#include <QBrush>
#include <QDialog>
#include <QEvent>
#include <QMessageBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRegion>
#include <QStyle>
#include <QToolButton>
#include <QWindow>

// Theme settings. Cell sizes and radii use logical pixels.
enum class MintDitherMode { Solid, Checker };

inline constexpr char MintTitleBase[] = "#68B440";
inline constexpr char MintTitleDither[] = "#81C35A";
inline constexpr auto MintTitleDitherMode = MintDitherMode::Checker;
inline constexpr int MintTitleCellSize = 2;
inline constexpr int MintTitleDitherStrength = 100; // 0 = base only, 100 = full accent colour.

inline constexpr char MintHighlightBase[] = "#BFDFAB";
inline constexpr char MintHighlightDither[] = "#CFE8BE";
inline constexpr auto MintHighlightDitherMode = MintDitherMode::Checker;
inline constexpr int MintHighlightCellSize = 2;
inline constexpr int MintHighlightDitherStrength = 100;

// Set a radius to 0 for square corners.
inline constexpr qreal MintCornerRadius = 8; // Window and title strip.
inline constexpr qreal MintHighlightCornerRadius = 6;

// Main window frame in logical pixels. The border also serves as the resize grip.
inline constexpr int MintWindowBorderWidth = 1;

// Outline for the main window in its normal state.
inline constexpr qreal MintWindowOutlineWidth = 0.25;
inline constexpr bool MintWindowOutlineEnabled = true;
inline constexpr char MintWindowOutlineColour[] = "#858B8D";

// Use the same outline geometry for clipping and drawing the rounded frame.
inline QPainterPath MintWindowShape(const QRectF& bounds, qreal inset = 0)
{
    const auto rect = bounds.adjusted(inset, inset, -inset, -inset);
    QPainterPath shape;
    if (rect.isEmpty()) return shape;
    const auto radius = qMax(qreal(0), MintCornerRadius - inset);
    if (radius > 0) shape.addRoundedRect(rect, radius, radius);
    else shape.addRect(rect);
    return shape;
}

// Generate the repeating checker tile at the configured colour strength.
inline QPixmap MintDitherTile(const char* base, const char* accent, MintDitherMode mode,
                              int cellSize, int strength)
{
    const QColor baseColour(base);
    const int percent = qBound(0, strength, 100);
    if (mode == MintDitherMode::Solid || percent == 0) {
        QPixmap tile(1, 1);
        tile.fill(baseColour);
        return tile;
    }

    const int cell = qBound(1, cellSize, 32);
    const QColor accentColour(accent);
    const auto mix = [percent](int a, int b) { return ((100 - percent) * a + percent * b + 50) / 100; };
    const QColor colour(mix(baseColour.red(), accentColour.red()),
                        mix(baseColour.green(), accentColour.green()),
                        mix(baseColour.blue(), accentColour.blue()));
    QPixmap tile(cell * 2, cell * 2);
    tile.fill(baseColour);
    QPainter painter(&tile);
    painter.fillRect(cell, 0, cell, cell, colour);
    painter.fillRect(0, cell, cell, cell, colour);
    painter.end();
    return tile;
}

class MintTitleBar final : public QWidget {
public:
    // Build the title bar and wire its buttons to the host window.
    explicit MintTitleBar(QWidget* frame, QWidget* parent, bool dialog = false)
        : QWidget(parent), frame(frame), tile(MintDitherTile(MintTitleBase, MintTitleDither, MintTitleDitherMode,
                             MintTitleCellSize, MintTitleDitherStrength))
    {
        setFixedHeight(36);

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(8, 0, 4, 0);
        layout->setSpacing(2);
        auto* icon = new QLabel(this);
        icon->setPixmap(frame->windowIcon().pixmap(24, 24));
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        layout->addWidget(icon);
        layout->addStretch();
        if (!dialog) {
            minimise = AddButton(*layout, tr("Minimise"), QStyle::SP_TitleBarMinButton);
            maximise = AddButton(*layout, tr("Maximise"), QStyle::SP_TitleBarMaxButton);
            connect(minimise, &QToolButton::clicked, frame, &QWidget::showMinimized);
            connect(maximise, &QToolButton::clicked, this, [this] { ToggleMaximised(); });
        }
        close = AddButton(*layout, tr("Close"), QStyle::SP_TitleBarCloseButton);
        connect(close, &QToolButton::clicked, frame, &QWidget::close);
        connect(frame, &QWidget::windowTitleChanged, this, [this] {
            setAccessibleName(this->frame->windowTitle());
            update();
        });
        setAccessibleName(frame->windowTitle());
    }

    // Refresh the title controls when the window leaves or enters its normal state.
    void RefreshWindowState()
    {
        if (!maximise) return;
        const bool maximised = frame->isMaximized();
        const auto text = maximised ? tr("Restore") : tr("Maximise");
        maximise->setIcon(style()->standardIcon(maximised ? QStyle::SP_TitleBarNormalButton
                                                        : QStyle::SP_TitleBarMaxButton));
        maximise->setToolTip(text);
        maximise->setAccessibleName(text);
        setVisible(!frame->isFullScreen());
        update();
    }

protected:
    // Paint the title bar pattern and draw the centred window title.
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        if (MintCornerRadius <= 0 || frame->isMaximized() || frame->isFullScreen()) {
            painter.drawTiledPixmap(rect(), tile);
        } else {
            // Curve the exposed top corners and keep the join with the menu square.
            QPainterPath background;
            background.setFillRule(Qt::WindingFill);
            const auto radius = qMin(MintCornerRadius, qMin(width(), height()) / qreal(2));
            background.addRoundedRect(QRectF(rect()), radius, radius);
            background.addRect(QRectF(0, radius, width(), height() - radius));
            painter.setRenderHint(QPainter::Antialiasing);
            painter.fillPath(background, QBrush(tile));
        }
        painter.setPen(QColor("#172C12"));
        // Reserve equal margins so the controls cannot pull the title off centre.
        const auto controls = (minimise ? minimise : close)->geometry();
        const int controlMargin = layoutDirection() == Qt::RightToLeft
            ? controls.right() + 1 : width() - controls.left();
        const int margin = qMax(38, controlMargin + 8);
        const auto label = QRect(margin, 0, width() - 2 * margin, height());
        if (label.isEmpty()) return;
        painter.drawText(label, Qt::AlignCenter,
                         fontMetrics().elidedText(frame->windowTitle(), Qt::ElideRight, label.width()));
    }

    // Record the press so a move starts only after the pointer crosses the drag threshold.
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            pressPosition = event->position().toPoint();
            pendingMove = true;
            event->accept();
        } else {
            QWidget::mousePressEvent(event);
        }
    }

    // Apply pointer movement to the active drag or mouse input.
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (pendingMove && event->buttons().testFlag(Qt::LeftButton) &&
            (event->position().toPoint() - pressPosition).manhattanLength() >= QApplication::startDragDistance()) {
            pendingMove = false;
            if (auto* handle = frame->windowHandle()) handle->startSystemMove();
        }
    }

    // End the active click or drag and release any held input.
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        pendingMove = false;
        QWidget::mouseReleaseEvent(event);
    }

    // Handle a double-click on the custom widget.
    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (!maximise || event->button() != Qt::LeftButton) {
            QWidget::mouseDoubleClickEvent(event);
            return;
        }
        pendingMove = false;
        ToggleMaximised();
        event->accept();
    }

private:
    class TitleButton final : public QToolButton {
    public:
        // Construct a themed window-control button.
        explicit TitleButton(QWidget* parent) : QToolButton(parent)
        {
            setAttribute(Qt::WA_Hover);
        }

    protected:
        // Paint the themed hover or press background under the button icon.
        void paintEvent(QPaintEvent*) override
        {
            QPainter painter(this);
            if (isEnabled() && (underMouse() || isDown() || hasFocus())) {
                static const QPixmap highlight = MintDitherTile(MintHighlightBase, MintHighlightDither, MintHighlightDitherMode,
                                   MintHighlightCellSize, MintHighlightDitherStrength);

                QPainterPath shape;
                const auto bounds = QRectF(rect()).adjusted(1, 1, -1, -1);
                if (MintHighlightCornerRadius > 0)
                    shape.addRoundedRect(bounds, MintHighlightCornerRadius, MintHighlightCornerRadius);
                else
                    shape.addRect(bounds);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.fillPath(shape, QBrush(highlight));
                if (isDown()) painter.fillPath(shape, QColor(23, 44, 18, 30));
                if (hasFocus()) painter.strokePath(shape, QPen(QColor("#487934")));
            }
            const auto size = iconSize();
            const QRect iconRect((width() - size.width()) / 2, (height() - size.height()) / 2,
                                 size.width(), size.height());
            icon().paint(&painter, iconRect, Qt::AlignCenter,
                         isEnabled() ? QIcon::Normal : QIcon::Disabled);
        }
    };

    // Create and add a title bar button with the chosen icon and label.
    QToolButton* AddButton(QHBoxLayout& layout, const QString& text, QStyle::StandardPixmap symbol)
    {
        auto* button = new TitleButton(this);
        button->setFixedSize(32, 28);
        button->setIcon(style()->standardIcon(symbol));
        button->setToolTip(text);
        button->setAccessibleName(text);
        layout.addWidget(button);
        return button;
    }

    // Switch the window between maximised and normal size.
    void ToggleMaximised()
    {
        if (frame->isMaximized()) frame->showNormal();
        else frame->showMaximized();
    }

    QWidget* frame;
    QPixmap tile;
    QToolButton* minimise = nullptr;
    QToolButton* maximise = nullptr;
    QToolButton* close = nullptr;
    QPoint pressPosition;
    bool pendingMove = false;
};


// Apply the shared chrome to the main window and Qt dialogs.
class MintDialogTheme final : public QObject {
public:
    using QObject::QObject;

protected:
    // Apply the shared title and frame treatment to Qt dialogs.
    bool eventFilter(QObject* target, QEvent* event) override
    {
        const auto type = event->type();
        if (type != QEvent::Polish && type != QEvent::Show &&
            type != QEvent::Resize && type != QEvent::WindowStateChange)
            return false;

        if (auto* dialog = qobject_cast<QDialog*>(target); dialog && dialog->isWindow()) {
            if (type == QEvent::Polish) {
                dialog->setWindowFlag(Qt::FramelessWindowHint);
            } else {
                if (type == QEvent::Show) AddDialogTitleBar(*dialog);
                UpdateCorners(*dialog);
            }
        } else if (type != QEvent::Polish) {
            auto* frame = qobject_cast<QMainWindow*>(target);
            if (frame && frame->isWindow() && frame->windowFlags().testFlag(Qt::FramelessWindowHint))
                UpdateCorners(*frame);
        }
        return false;
    }

private:
    // Update the window mask to suit its current frame and state.
    static void UpdateCorners(QWidget& frame)
    {
        if (MintCornerRadius <= 0 || frame.isMaximized() || frame.isFullScreen()) {
            if (!frame.mask().isEmpty()) frame.clearMask();
            return;
        }

        const QRegion mask(MintWindowShape(QRectF(frame.rect())).toFillPolygon().toPolygon());
        if (frame.mask() != mask) frame.setMask(mask);
    }

    // Insert the custom title bar into a dialog's existing layout.
    static void AddDialogTitleBar(QDialog& dialog)
    {
        auto* layout = dialog.layout();
        if (!layout || layout->menuBar()) return;
        layout->setMenuBar(new MintTitleBar(&dialog, &dialog, true));
        if (!qobject_cast<QMessageBox*>(&dialog) &&
            layout->sizeConstraint() != QLayout::SetFixedSize &&
            dialog.minimumSize() != dialog.maximumSize())
            dialog.setSizeGripEnabled(true);
    }
};
