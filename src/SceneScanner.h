// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#pragma once

#include <QtCore/QAtomicInt>
#include <QtCore/QMetaType>
#include <QtCore/QObject>
#include <QtCore/QVector>

#include "SceneCache.h"
#include "SceneDetector.h"

struct SceneScanOptions
{
    // "auto": the graphics card if it can decode this file, else the processor.
    // "hardware": the graphics card or nothing. "software": the processor only.
    QString decoder = QStringLiteral("auto");
    // Decoder threads when the processor decodes. 0 lets FFmpeg use every core.
    int threads = 0;
};
Q_DECLARE_METATYPE(SceneScanOptions)

// Finds where the shots change in a video file. Lives on a worker thread.
//
// Two passes. The first reads only the packet flags of the video stream and
// reports the keyframes. That takes seconds even for a large file, and an
// encoder puts most keyframes on cuts, so the seek bar can show a first draft
// at once. The second pass decodes every frame, shrinks it to 64x36 grey and
// measures how much it differs from the one before. The cuts come from that.
//
// The decode is the cost. A graphics card does it at 70-130 times real time
// with the processor almost idle. When the card cannot decode the file, the
// "auto" decoder falls back to the processor.
class SceneScanner : public QObject
{
    Q_OBJECT

public:
    explicit SceneScanner(QObject *parent = nullptr);

    // Called from the GUI thread. The scan polls it and stops work whose id is
    // superseded, so opening the next file does not wait for this one.
    void setCurrentRequest(int id) { m_currentRequest.storeRelaxed(id); }

    // Tests use a temporary directory. Call before the first scan.
    void setCacheDirectory(const QString &directory) { m_cache = SceneCache(directory); }
    void setCacheEnabled(bool enabled) { m_cacheEnabled = enabled; }

public slots:
    void scan(const QString &mediaPath, int requestId, const SceneScanOptions &options);
    // Drops the cache entry, so the next scan decodes again.
    void forget(const QString &mediaPath);

signals:
    void keyframesFound(int requestId, const QVector<double> &seconds);
    void progress(int requestId, int percent);
    // `decoder` names what decoded the frames: a hardware device type such as
    // "vaapi", or "software".
    void finished(int requestId, const SceneFrames &frames, const QString &decoder,
                  bool fromCache);
    void failed(int requestId, const QString &reason);

private:
    enum class PassResult { Done, Cancelled, NoHardware, HardwareFailed, Failed };

    bool cancelled(int requestId) const
    {
        return m_currentRequest.loadRelaxed() != requestId;
    }

    bool keyframePass(const QString &path, int requestId, QVector<double> *seconds,
                      QString *error);
    PassResult decodePass(const QString &path, int requestId, bool hardware,
                          bool hardwareOnly, int threads, SceneFrames *frames,
                          QString *decoder, QString *error);

    QAtomicInt m_currentRequest{0};
    SceneCache m_cache;
    bool m_cacheEnabled = true;
};
