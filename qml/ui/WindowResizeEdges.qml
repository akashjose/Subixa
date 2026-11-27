// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

import QtQuick
import QtQuick.Window
import Subixa

// The resize zones of a frameless window: four edges and four corners, laid
// over the window's own content.
//
// A native frame resizes from a margin outside the window. A frameless one has
// no outside, so the zones have to be inside it, on top of whatever is at the
// edge -- which is why they are thin. Each one hands the resize to the
// compositor with startSystemResize(), for the same reason the title bar uses
// startSystemMove(): the window manager then treats it as its own resize, snap
// constraints and all.
//
// Fill the window with this and place it above everything else. It switches
// itself off while the window is maximised or fullscreen, where a resize zone
// would only steal clicks from the edge of the content.
Item {
    id: edges

    required property Window window
    property bool active: true

    readonly property bool live: edges.active && edges.window !== null
                                 && edges.window.visibility === Window.Windowed

    readonly property int e: Theme.size.resizeEdge
    readonly property int c: Theme.size.resizeCorner

    // Each zone as the edges it moves and where it sits. A corner is two strips
    // the edge's thickness, running `c` along each side, rather than a c-by-c
    // square: a square would lay a dead patch over the content's corner.
    //
    // Corners come after the edges, so they sit above the edges they join.
    readonly property var zones: [
        { mask: Qt.TopEdge,    cursor: Qt.SizeVerCursor, x: c, y: 0, w: -2 * c, h: e, fw: true },
        { mask: Qt.BottomEdge, cursor: Qt.SizeVerCursor, x: c, y: -e, w: -2 * c, h: e, fw: true, fromBottom: true },
        { mask: Qt.LeftEdge,   cursor: Qt.SizeHorCursor, x: 0, y: c, w: e, h: -2 * c, fh: true },
        { mask: Qt.RightEdge,  cursor: Qt.SizeHorCursor, x: -e, y: c, w: e, h: -2 * c, fh: true, fromRight: true },

        { mask: Qt.TopEdge | Qt.LeftEdge,     cursor: Qt.SizeFDiagCursor, x: 0, y: 0, w: c, h: e },
        { mask: Qt.TopEdge | Qt.LeftEdge,     cursor: Qt.SizeFDiagCursor, x: 0, y: 0, w: e, h: c },
        { mask: Qt.TopEdge | Qt.RightEdge,    cursor: Qt.SizeBDiagCursor, x: -c, y: 0, w: c, h: e, fromRight: true },
        { mask: Qt.TopEdge | Qt.RightEdge,    cursor: Qt.SizeBDiagCursor, x: -e, y: 0, w: e, h: c, fromRight: true },
        { mask: Qt.BottomEdge | Qt.LeftEdge,  cursor: Qt.SizeBDiagCursor, x: 0, y: -e, w: c, h: e, fromBottom: true },
        { mask: Qt.BottomEdge | Qt.LeftEdge,  cursor: Qt.SizeBDiagCursor, x: 0, y: -c, w: e, h: c, fromBottom: true },
        { mask: Qt.BottomEdge | Qt.RightEdge, cursor: Qt.SizeFDiagCursor, x: -c, y: -e, w: c, h: e, fromRight: true, fromBottom: true },
        { mask: Qt.BottomEdge | Qt.RightEdge, cursor: Qt.SizeFDiagCursor, x: -e, y: -c, w: e, h: c, fromRight: true, fromBottom: true }
    ]

    Repeater {
        model: edges.zones

        delegate: MouseArea {
            required property var modelData

            // Negative offsets count from the far edge, and a negative span is
            // "the full length less this much", so one table covers every size.
            x: modelData.fromRight ? edges.width + modelData.x : modelData.x
            y: modelData.fromBottom ? edges.height + modelData.y : modelData.y
            width: modelData.fw ? edges.width + modelData.w : modelData.w
            height: modelData.fh ? edges.height + modelData.h : modelData.h

            visible: edges.live
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            cursorShape: modelData.cursor
            // On press rather than after a drag threshold: the compositor runs
            // the resize from here, and a threshold would make the edge feel
            // sticky.
            onPressed: edges.window.startSystemResize(modelData.mask)
        }
    }
}
