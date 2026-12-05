// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import Subixa

// The title bar of a frameless window, drawn from the theme.
//
// Without this, GNOME on Wayland leaves the frame to the client, and Qt fills
// it with its own decoration plugin: an imitation of the desktop's title bar
// that knows nothing about Theme, plus a light 1px outline round the whole
// window that makes a snapped window look a pixel short of the edge.
//
// Moving and resizing are handed to the compositor through startSystemMove()
// and startSystemResize() rather than done here by following the pointer. That
// is what keeps edge snapping, tiling, workspace drags and the compositor's own
// edge resistance working: to the window manager the drag is indistinguishable
// from one that started on a native frame.
//
// On Windows the window keeps its system frame and NativeFrame takes the
// caption away underneath it, so there the system does the moving, resizing
// and snapping itself and the handlers below never see a press.
Rectangle {
    id: control

    required property Window window
    // Whether the window's caption is this bar's, as opposed to the bar merely
    // being visible. A fullscreen window hides the bar and still owns the
    // caption, and handing it back to the system would rebuild the frame on
    // every switch.
    property bool owned: control.visible
    property string title: ""
    // The detached browser has no use for minimise: it is closed to dock it.
    property bool showMinimize: true
    property bool showMaximize: true

    readonly property bool maximized: control.window
                                      && control.window.visibility === Window.Maximized

    implicitHeight: Theme.size.titleBarHeight
    color: Theme.color.bgRaised

    function toggleMaximized() {
        if (control.maximized)
            control.window.showNormal()
        else
            control.window.showMaximized()
    }

    NativeFrame {
        id: nativeFrame
        window: control.window
        active: control.owned
        caption: control
        systemMenuButton: appIcon
        minimizeButton: minimizeControl
        maximizeButton: maximizeControl
        closeButton: closeControl
        // The bar's own colour, so the border's top row, which lies over the
        // bar, disappears into it rather than reading as a gap at the screen
        // edge.
        borderColor: control.color
        onMaximizeClicked: if (control.showMaximize) control.toggleMaximized()
    }

    // Behind the buttons, so a press on a button is the button's. A handler on
    // the bar itself would be a parent of the buttons and could take a drag
    // that started on one.
    Item {
        anchors.fill: parent

        DragHandler {
            target: null
            // Only once the pointer has moved past the drag threshold, so a
            // double-click is still a double-click and not the start of a move.
            onActiveChanged: if (active) control.window.startSystemMove()
        }

        TapHandler {
            acceptedButtons: Qt.LeftButton
            onDoubleTapped: if (control.showMaximize) control.toggleMaximized()
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Theme.space.lg
        anchors.rightMargin: Theme.space.xs
        spacing: Theme.space.xxs

        // The application icon, on every platform, so the bar reads the same
        // everywhere. On Windows it is also the system menu, as on a native
        // caption: NativeFrame reports it to Windows as HTSYSMENU.
        Image {
            id: appIcon
            Layout.preferredWidth: Theme.size.titleBarIcon
            Layout.preferredHeight: Theme.size.titleBarIcon
            Layout.rightMargin: Theme.space.sm
            source: "qrc:/icons/subixa.svg"
            sourceSize.width: Theme.size.titleBarIcon * Screen.devicePixelRatio
            sourceSize.height: Theme.size.titleBarIcon * Screen.devicePixelRatio
            fillMode: Image.PreserveAspectFit
            smooth: true
        }

        AppText {
            Layout.fillWidth: true
            text: control.title
            textFormat: Text.PlainText
            elide: Text.ElideRight
            // Dimmed when the window is not focused, as every native frame is:
            // with two Subixa windows open, it is the only cue which one has
            // the keyboard.
            color: control.window && control.window.active
                   ? Theme.color.textSecondary : Theme.color.textTertiary
            font.family: Theme.type.sans
            font.pixelSize: Theme.type.labelSize
            font.weight: Theme.type.weightMedium
        }

        IconButton {
            id: minimizeControl
            visible: control.showMinimize
            size: Theme.size.iconButtonSm
            iconName: "window-minimize"
            tooltip: "Minimise"
            focusPolicy: Qt.NoFocus
            onClicked: control.window.showMinimized()
        }

        IconButton {
            id: maximizeControl
            visible: control.showMaximize
            size: Theme.size.iconButtonSm
            iconName: control.maximized ? "window-restore" : "window-maximize"
            // On Windows the system draws Snap Layouts here instead of a tooltip.
            tooltip: nativeFrame.active && nativeFrame.supported
                     ? "" : (control.maximized ? "Restore" : "Maximise")
            externalHover: nativeFrame.maximizeHovered
            externalPress: nativeFrame.maximizePressed
            focusPolicy: Qt.NoFocus
            onClicked: control.toggleMaximized()
        }

        IconButton {
            id: closeControl
            size: Theme.size.iconButtonSm
            iconName: "window-close"
            variant: "danger"
            tooltip: "Close"
            focusPolicy: Qt.NoFocus
            // close() rather than hide(), so the window's onClosing runs: the
            // main window saves its preferences there, and the detached browser
            // docks itself.
            onClicked: control.window.close()
        }
    }

    // The seam between the chrome and the picture. A hairline rather than a
    // shade step, matching the panel header.
    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: Theme.stroke.hairline
        color: Theme.color.borderSubtle
    }
}
