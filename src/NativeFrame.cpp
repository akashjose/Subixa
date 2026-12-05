// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#include "NativeFrame.h"

#ifdef Q_OS_WIN
#include <QtCore/QAbstractNativeEventFilter>
#include <QtCore/QCoreApplication>
#include <QtCore/QList>

#include <algorithm>
#include <cstdlib>

// After the Qt headers, with both guards: see main.cpp.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#endif

#ifdef Q_OS_WIN
namespace {

// One filter for the process, shared by every frame. Qt hands each native
// message to every installed filter, so the filter only routes: each frame
// decides for itself whether the message is for its window.
class FrameFilter : public QAbstractNativeEventFilter
{
public:
    bool nativeEventFilter(const QByteArray &eventType, void *message,
                           qintptr *result) override
    {
        // Both: messages sent to the window procedure arrive as generic, and
        // posted input -- every real click -- arrives from the event
        // dispatcher.
        if (eventType != "windows_generic_MSG" && eventType != "windows_dispatcher_MSG")
            return false;
        // The dispatcher passes no result: a posted message has no return
        // value, and filtering one only means it is not dispatched. Writing
        // through the null pointer is what this guards against.
        qintptr unused = 0;
        if (!result)
            result = &unused;
        // A copy: a frame can unregister itself from inside its handler, by
        // way of a QML binding that reacts to maximizeClicked().
        const QList<NativeFrame *> frames = m_frames;
        for (NativeFrame *frame : frames) {
            if (frame->handleNativeMessage(message, result))
                return true;
        }
        return false;
    }

    void add(NativeFrame *frame)
    {
        if (!m_installed) {
            QCoreApplication::instance()->installNativeEventFilter(this);
            m_installed = true;
        }
        if (!m_frames.contains(frame))
            m_frames.append(frame);
    }

    void remove(NativeFrame *frame) { m_frames.removeAll(frame); }

private:
    QList<NativeFrame *> m_frames;
    bool m_installed = false;
};

FrameFilter &frameFilter()
{
    // Never destroyed. It outlives every frame by construction, and removing
    // it from an application that is itself being torn down gains nothing.
    static FrameFilter *filter = new FrameFilter;
    return *filter;
}

// The width of the sizing border Windows draws round a resizable window, in
// physical pixels at the window's DPI. The same figure is the depth by which a
// maximised window overhangs its monitor, which is why both uses share it.
int frameThickness(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    return GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi)
           + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// How near a screen edge, in pixels at 100% scaling, a dragged window's visible
// edge must come before it is pulled onto it. Far enough to catch a window let
// go by hand, near enough that a window meant to overhang the edge is not held
// back: dragged further, it moves past as before.
constexpr int kEdgeSnapDistance = 10;

bool itemContains(const QQuickItem *item, const QPointF &scenePoint)
{
    if (!item || !item->isVisible())
        return false;
    return item->mapRectToScene(QRectF(0, 0, item->width(), item->height()))
        .contains(scenePoint);
}

}  // namespace
#endif  // Q_OS_WIN

NativeFrame::NativeFrame(QObject *parent)
    : QObject(parent)
{
}

NativeFrame::~NativeFrame()
{
#ifdef Q_OS_WIN
    frameFilter().remove(this);
#endif
}

bool NativeFrame::supported() const
{
#ifdef Q_OS_WIN
    return true;
#else
    return false;
#endif
}

void NativeFrame::setWindow(QQuickWindow *window)
{
    if (m_window == window)
        return;
    if (m_window)
        disconnect(m_window, nullptr, this, nullptr);
    m_window = window;
    if (m_window) {
        // The platform window does not exist until the window is first shown,
        // so there is no frame to recompute before then.
        connect(m_window, &QWindow::visibleChanged, this, [this](bool visible) {
            if (visible && engaged())
                refreshFrame();
        });
    }
    updateRegistration();
    emit windowChanged();
}

void NativeFrame::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    updateRegistration();
    emit activeChanged();
}

void NativeFrame::setCaption(QQuickItem *item)
{
    if (m_caption == item)
        return;
    m_caption = item;
    emit itemsChanged();
}

void NativeFrame::setSystemMenuButton(QQuickItem *item)
{
    if (m_systemMenuButton == item)
        return;
    m_systemMenuButton = item;
    emit itemsChanged();
}

void NativeFrame::setMinimizeButton(QQuickItem *item)
{
    if (m_minimizeButton == item)
        return;
    m_minimizeButton = item;
    emit itemsChanged();
}

void NativeFrame::setMaximizeButton(QQuickItem *item)
{
    if (m_maximizeButton == item)
        return;
    m_maximizeButton = item;
    emit itemsChanged();
}

void NativeFrame::setCloseButton(QQuickItem *item)
{
    if (m_closeButton == item)
        return;
    m_closeButton = item;
    emit itemsChanged();
}

void NativeFrame::setBorderColor(const QColor &color)
{
    if (m_borderColor == color)
        return;
    m_borderColor = color;
    applyBorderColor();
    emit borderColorChanged();
}

bool NativeFrame::engaged() const
{
    return supported() && m_active && m_window;
}

void NativeFrame::updateRegistration()
{
#ifdef Q_OS_WIN
    const bool want = engaged();
    if (want == m_registered)
        return;
    m_registered = want;
    if (want)
        frameFilter().add(this);
    else
        frameFilter().remove(this);
    setMaximizeState(false, false);
    refreshFrame();
#endif
}

void NativeFrame::refreshFrame()
{
#ifdef Q_OS_WIN
    if (!m_window || !m_window->handle())
        return;

    // Qt calls the client rectangle the window's geometry, and that is what is
    // saved and restored between runs. Taking the caption away leaves the outer
    // rectangle where it is and grows the client upwards, so without this the
    // content would jump up by a caption's height -- and a restored position
    // would creep up by that much on every launch.
    const QRect before = m_window->geometry();
    const Qt::WindowStates states = m_window->windowStates();

    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER
                     | SWP_NOOWNERZORDER | SWP_NOACTIVATE);

    // A maximised or fullscreen window is sized by the system, not by us.
    if (!(states & (Qt::WindowMaximized | Qt::WindowFullScreen | Qt::WindowMinimized)))
        m_window->setGeometry(before);

    applyBorderColor();
#endif
}

void NativeFrame::applyBorderColor()
{
#ifdef Q_OS_WIN
    if (!m_window || !m_window->handle())
        return;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    COLORREF color = DWMWA_COLOR_DEFAULT;
    if (m_registered && m_borderColor.isValid())
        color = RGB(m_borderColor.red(), m_borderColor.green(), m_borderColor.blue());
    // Fails on Windows 10, which has no such attribute and no coloured border
    // to change.
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &color, sizeof(color));
#endif
}

void NativeFrame::snapToScreenEdges(void *windowRect) const
{
#ifdef Q_OS_WIN
    auto *proposed = static_cast<RECT *>(windowRect);
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());

    // The window rectangle includes the invisible resize margins. What has to
    // meet the screen edge is the visible frame inside them, and the distance
    // between the two does not change while the window moves.
    RECT window;
    RECT frame;
    if (!GetWindowRect(hwnd, &window)
        || FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame,
                                        sizeof(frame))))
        return;
    const RECT visible{proposed->left + (frame.left - window.left),
                       proposed->top + (frame.top - window.top),
                       proposed->right - (window.right - frame.right),
                       proposed->bottom - (window.bottom - frame.bottom)};

    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromRect(&visible, MONITOR_DEFAULTTONEAREST), &monitor))
        return;
    const RECT &screen = monitor.rcMonitor;
    // The target is the work area, so the bottom edge meets the taskbar rather
    // than slides under it.
    const RECT &work = monitor.rcWork;
    const int reach = MulDiv(kEdgeSnapDistance, static_cast<int>(GetDpiForWindow(hwnd)), 96);

    // An edge that another monitor continues past is a seam to cross, not an
    // edge to stop at: catching there would put a hitch in every drag from one
    // screen to the next. The probe sits just outside the monitor, level with
    // the window where the window overlaps it.
    const LONG probeX = std::clamp((visible.left + visible.right) / 2, screen.left,
                                   screen.right - 1);
    const LONG probeY = std::clamp((visible.top + visible.bottom) / 2, screen.top,
                                   screen.bottom - 1);
    const auto outerEdge = [](LONG x, LONG y) {
        return MonitorFromPoint(POINT{x, y}, MONITOR_DEFAULTTONULL) == nullptr;
    };
    const auto withinReach = [reach](LONG edge, LONG target) {
        return std::abs(edge - target) <= reach;
    };

    LONG dx = 0;
    if (withinReach(visible.left, work.left) && outerEdge(screen.left - 1, probeY))
        dx = work.left - visible.left;
    else if (withinReach(visible.right, work.right) && outerEdge(screen.right, probeY))
        dx = work.right - visible.right;

    LONG dy = 0;
    if (withinReach(visible.top, work.top) && outerEdge(probeX, screen.top - 1))
        dy = work.top - visible.top;
    else if (withinReach(visible.bottom, work.bottom) && outerEdge(probeX, screen.bottom))
        dy = work.bottom - visible.bottom;

    OffsetRect(proposed, dx, dy);
#else
    Q_UNUSED(windowRect);
#endif
}

void NativeFrame::setMaximizeState(bool hovered, bool pressed)
{
    if (m_maximizeHovered == hovered && m_maximizePressed == pressed)
        return;
    m_maximizeHovered = hovered;
    m_maximizePressed = pressed;
    emit maximizeStateChanged();
}

long NativeFrame::hitTestAt(int screenX, int screenY) const
{
#ifdef Q_OS_WIN
    if (!m_window || !m_window->handle())
        return HTNOWHERE;
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());

    // The real borders first: anything outside the client area is the
    // system's own resize margin, and Windows knows which one.
    const LRESULT system =
        DefWindowProcW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(screenX, screenY));
    if (system != HTCLIENT)
        return static_cast<long>(system);

    POINT point{screenX, screenY};
    ScreenToClient(hwnd, &point);

    // The caption's strip has no border above it any more, so the top resize
    // margin has to come out of the client area. Not when maximised: there is
    // nothing to resize, and the strip would steal the top of the buttons from
    // a pointer flung at the screen edge.
    if (!IsZoomed(hwnd) && !(m_window->windowStates() & Qt::WindowFullScreen)) {
        const int edge = frameThickness(hwnd);
        if (point.y < edge) {
            RECT client;
            GetClientRect(hwnd, &client);
            return point.x < edge                  ? HTTOPLEFT
                   : point.x >= client.right - edge ? HTTOPRIGHT
                                                    : HTTOP;
        }
    }

    const qreal dpr = m_window->devicePixelRatio();
    const QPointF scenePoint(point.x / dpr, point.y / dpr);

    if (itemContains(m_maximizeButton, scenePoint))
        return HTMAXBUTTON;
    if (itemContains(m_systemMenuButton, scenePoint))
        return HTSYSMENU;
    if (itemContains(m_minimizeButton, scenePoint) || itemContains(m_closeButton, scenePoint))
        return HTCLIENT;
    if (itemContains(m_caption, scenePoint))
        return HTCAPTION;
    return HTCLIENT;
#else
    Q_UNUSED(screenX);
    Q_UNUSED(screenY);
    return 0;
#endif
}

bool NativeFrame::handleNativeMessage(void *message, qintptr *result)
{
#ifdef Q_OS_WIN
    if (!m_registered || !m_window || !m_window->handle())
        return false;

    MSG *msg = static_cast<MSG *>(message);
    const HWND hwnd = reinterpret_cast<HWND>(m_window->winId());
    if (msg->hwnd != hwnd)
        return false;

    switch (msg->message) {
    case WM_NCCALCSIZE: {
        if (!msg->wParam)
            return false;
        auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam);
        const LONG top = params->rgrc[0].top;
        // Windows lays out the full frame, and the caption's strip is then
        // handed back to the client. Left, right and bottom keep the system's
        // borders: those are the resize margins and what DWM hangs the shadow
        // and the rounded corners on.
        *result = DefWindowProcW(hwnd, WM_NCCALCSIZE, msg->wParam, msg->lParam);
        params->rgrc[0].top = top;
        // Maximised, the window overhangs the monitor by its border on every
        // side. Windows has already taken that back off the other three.
        if (IsZoomed(hwnd))
            params->rgrc[0].top += frameThickness(hwnd);
        return true;
    }

    case WM_NCHITTEST:
        *result = hitTestAt(GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam));
        return true;

    // The first point at which the window certainly has a native handle to
    // set the border on. The QWindow's visibleChanged comes too early for it.
    case WM_SHOWWINDOW:
        if (msg->wParam)
            applyBorderColor();
        return false;

    // The user's drag or resize, from start to finish.
    case WM_ENTERSIZEMOVE:
        m_inSizeMove = true;
        return false;
    case WM_EXITSIZEMOVE:
        m_inSizeMove = false;
        return false;

    // A drag reaches the window as one of these per step, with the window
    // rectangle it is about to take, which the receiver may change. WM_MOVING
    // would be the obvious message, and measured on Windows 11 a caption drag
    // never sends it. Only a move of the user's counts: a resize changes the
    // size too, and so does Aero Snap, and neither is ours to adjust. Not
    // consumed, so Qt and the system still see the corrected position.
    case WM_WINDOWPOSCHANGING: {
        if (!m_inSizeMove || !msg->lParam)
            return false;
        auto *pos = reinterpret_cast<WINDOWPOS *>(msg->lParam);
        if (pos->flags & SWP_NOMOVE)
            return false;
        RECT current;
        if (!GetWindowRect(hwnd, &current))
            return false;
        const int width = current.right - current.left;
        const int height = current.bottom - current.top;
        if (!(pos->flags & SWP_NOSIZE) && (pos->cx != width || pos->cy != height))
            return false;
        RECT proposed{pos->x, pos->y, pos->x + width, pos->y + height};
        snapToScreenEdges(&proposed);
        pos->x = proposed.left;
        pos->y = proposed.top;
        return false;
    }

    // Over HTMAXBUTTON the pointer is in the non-client area as far as Windows
    // is concerned, so these arrive instead of the client messages QML would
    // have turned into hover and press.
    case WM_NCMOUSEMOVE:
        if (msg->wParam == HTMAXBUTTON) {
            if (!m_maximizeHovered) {
                // WM_NCMOUSELEAVE is only sent to a window that asks for it.
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE | TME_NONCLIENT;
                track.hwndTrack = hwnd;
                TrackMouseEvent(&track);
            }
            setMaximizeState(true, m_maximizePressed);
        } else if (!m_maximizePressed) {
            setMaximizeState(false, false);
        }
        // Not consumed: the system's own hover handling is what opens Snap
        // Layouts.
        return false;

    case WM_NCMOUSELEAVE:
        if (!m_maximizePressed)
            setMaximizeState(false, false);
        return false;

    case WM_MOUSEMOVE:
        // While the button is held the mouse is captured, so the pointer
        // arrives here wherever it is. The button stays pressed and shows
        // whether a release now would count, as a native button does.
        if (m_maximizePressed) {
            POINT cursor;
            GetCursorPos(&cursor);
            setMaximizeState(hitTestAt(cursor.x, cursor.y) == HTMAXBUTTON, true);
        } else {
            setMaximizeState(false, false);
        }
        return false;

    case WM_NCLBUTTONDOWN:
    case WM_NCLBUTTONDBLCLK:
        if (msg->wParam != HTMAXBUTTON)
            return false;
        // Consumed, or DefWindowProc runs its own modal button tracking and
        // paints a classic caption button over the QML one. Consuming it has a
        // cost: Windows then sends no WM_NCLBUTTONUP. Capturing the mouse
        // brings the release back, as an ordinary WM_LBUTTONUP.
        SetCapture(hwnd);
        setMaximizeState(true, true);
        *result = 0;
        return true;

    case WM_LBUTTONUP:
    case WM_NCLBUTTONUP: {
        if (!m_maximizePressed)
            return false;
        POINT cursor;
        GetCursorPos(&cursor);
        const bool over = hitTestAt(cursor.x, cursor.y) == HTMAXBUTTON;
        setMaximizeState(over, false);
        ReleaseCapture();
        // A release away from the button is a cancelled click, as on a
        // native caption.
        if (over)
            emit maximizeClicked();
        *result = 0;
        return true;
    }

    case WM_CAPTURECHANGED:
        if (m_maximizePressed && reinterpret_cast<HWND>(msg->lParam) != hwnd)
            setMaximizeState(false, false);
        return false;

    default:
        return false;
    }
#else
    Q_UNUSED(message);
    Q_UNUSED(result);
    return false;
#endif
}
