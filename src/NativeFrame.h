// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#pragma once

#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtGui/QColor>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>

// Lets Subixa's own title bar stand in for the system caption on Windows
// without giving up what the system caption does.
//
// A frameless window on Windows loses Snap Layouts, the minimise and maximise
// animations, the system menu and edge resizing, because all of those hang off
// a window that *has* a caption. So the window keeps its ordinary style, and
// this takes the caption away underneath it instead:
//
//   WM_NCCALCSIZE  hands the caption's strip to the client area, which the QML
//                  title bar then fills. The left, right and bottom borders
//                  stay as Windows drew them -- invisible resize margins, the
//                  shadow and the rounded corners all come from there.
//   WM_NCHITTEST   tells Windows what each part of the QML title bar is: a
//                  top resize strip, the caption itself, and the maximise
//                  button. Answering HTMAXBUTTON for that button is what makes
//                  Windows 11 show Snap Layouts on hover.
//   WM_WINDOWPOSCHANGING
//                  pulls a dragged window flush against a screen edge it comes
//                  near. Windows itself only stops the top edge, so by hand a
//                  window otherwise ends a pixel or two short of, or past, the
//                  others.
//
// Windows 11 also draws a 1px border round every window that is neither
// maximised nor snapped full-screen, and with the caption gone its top row
// lies over the first row of the title bar. In the system's light-mode grey
// against a dark bar, a window pushed to the top of the screen looks a pixel
// short of it. `borderColor` paints that border in the theme's colour instead.
//
// Qt keeps its geometry consistent because it measures its frame margins from
// the real window and client rectangles, which it does precisely so that a
// native event filter can take the caption away.
//
// Qt 6.11's own Qt::ExpandedClientAreaHint looks like the same thing and is
// not usable here: on Windows it lays the content out 6 px wider than the
// client area it leaves, so the right edge of the window -- where the close
// button is -- is clipped, and it answers every hit test as client area, so
// it gives none of the native behaviour either.
//
// On every other platform this does nothing, and `supported` says so.
class NativeFrame : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QQuickWindow *window READ window WRITE setWindow NOTIFY windowChanged)
    // Whether the caption is Subixa's. False hands the window back to the
    // system frame.
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    // The title bar. A point over it is the caption unless it is over one of
    // the buttons below.
    Q_PROPERTY(QQuickItem *caption READ caption WRITE setCaption NOTIFY itemsChanged)
    // The application icon. Windows treats it as the caption's icon: a click
    // opens the system menu and a double-click closes the window.
    Q_PROPERTY(QQuickItem *systemMenuButton READ systemMenuButton WRITE setSystemMenuButton
                   NOTIFY itemsChanged)
    Q_PROPERTY(QQuickItem *minimizeButton READ minimizeButton WRITE setMinimizeButton
                   NOTIFY itemsChanged)
    Q_PROPERTY(QQuickItem *maximizeButton READ maximizeButton WRITE setMaximizeButton
                   NOTIFY itemsChanged)
    Q_PROPERTY(QQuickItem *closeButton READ closeButton WRITE setCloseButton
                   NOTIFY itemsChanged)
    // The colour Windows 11 draws the window's 1px border in while the caption
    // is Subixa's. Invalid leaves the system's choice. Windows 10 draws no
    // coloured border and ignores it.
    Q_PROPERTY(QColor borderColor READ borderColor WRITE setBorderColor
                   NOTIFY borderColorChanged)
    Q_PROPERTY(bool supported READ supported CONSTANT)
    // Windows owns the pointer over the maximise button -- that is the price of
    // Snap Layouts -- so the button never sees its own hover or press. These
    // carry them to it instead.
    Q_PROPERTY(bool maximizeHovered READ maximizeHovered NOTIFY maximizeStateChanged)
    Q_PROPERTY(bool maximizePressed READ maximizePressed NOTIFY maximizeStateChanged)

public:
    explicit NativeFrame(QObject *parent = nullptr);
    ~NativeFrame() override;

    QQuickWindow *window() const { return m_window; }
    void setWindow(QQuickWindow *window);
    bool active() const { return m_active; }
    void setActive(bool active);
    QQuickItem *caption() const { return m_caption; }
    void setCaption(QQuickItem *item);
    QQuickItem *systemMenuButton() const { return m_systemMenuButton; }
    void setSystemMenuButton(QQuickItem *item);
    QQuickItem *minimizeButton() const { return m_minimizeButton; }
    void setMinimizeButton(QQuickItem *item);
    QQuickItem *maximizeButton() const { return m_maximizeButton; }
    void setMaximizeButton(QQuickItem *item);
    QQuickItem *closeButton() const { return m_closeButton; }
    void setCloseButton(QQuickItem *item);
    QColor borderColor() const { return m_borderColor; }
    void setBorderColor(const QColor &color);

    bool supported() const;
    bool maximizeHovered() const { return m_maximizeHovered; }
    bool maximizePressed() const { return m_maximizePressed; }

    // The native event filter's entry point. `message` is a MSG*, kept as void*
    // so windows.h stays out of this header.
    bool handleNativeMessage(void *message, qintptr *result);

signals:
    void windowChanged();
    void activeChanged();
    void itemsChanged();
    void borderColorChanged();
    void maximizeStateChanged();
    // A full click on the maximise button: pressed and released over it.
    void maximizeClicked();

private:
    // True when this frame is in charge of the window's caption right now.
    bool engaged() const;
    // Makes Windows recompute the frame after `engaged()` changes, keeping the
    // client rectangle -- what Qt and the saved geometry call the window --
    // where it was.
    void refreshFrame();
    // Hands the border colour to Windows: `m_borderColor` while engaged, and
    // the system's default otherwise.
    void applyBorderColor();
    // Moves a proposed window rectangle, a RECT* passed as void*, so that a
    // visible edge near a screen edge lands on it.
    void snapToScreenEdges(void *windowRect) const;
    void setMaximizeState(bool hovered, bool pressed);
    // What Windows should take the point to be, as a WM_NCHITTEST code. The
    // point is in screen pixels, as the message carries it.
    long hitTestAt(int screenX, int screenY) const;
    void updateRegistration();

    QPointer<QQuickWindow> m_window;
    bool m_active = false;
    bool m_registered = false;
    QPointer<QQuickItem> m_caption;
    QPointer<QQuickItem> m_systemMenuButton;
    QPointer<QQuickItem> m_minimizeButton;
    QPointer<QQuickItem> m_maximizeButton;
    QPointer<QQuickItem> m_closeButton;
    QColor m_borderColor;
    // Between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE: the user is dragging or
    // resizing the window.
    bool m_inSizeMove = false;
    bool m_maximizeHovered = false;
    bool m_maximizePressed = false;
};
