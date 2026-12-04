// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#pragma once

#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QThread>
#include <QtQml/qqmlregistration.h>

#include "SceneDetector.h"
#include "SceneScanner.h"

// QML-facing owner of the scene scan: where the shots change in the open file,
// and how busy the picture is along it. Runs a SceneScanner on its own thread,
// as SubtitleManager runs its extractor.
//
// The four settings are plain properties that Main.qml binds to the stored
// preferences. Sensitivity applies at once: the cuts are derived again from
// the frames already in memory. The decoder and processor settings apply to
// the next scan, which rescan() starts on demand.
class SceneManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QString decoderMode READ decoderMode WRITE setDecoderMode
                   NOTIFY decoderModeChanged)
    Q_PROPERTY(QString cpuUse READ cpuUse WRITE setCpuUse NOTIFY cpuUseChanged)
    Q_PROPERTY(QString sensitivity READ sensitivity WRITE setSensitivity
                   NOTIFY sensitivityChanged)

    // Cut times in seconds, ascending, on mpv's timeline.
    Q_PROPERTY(QList<qreal> cuts READ cuts NOTIFY cutsChanged)
    // True while `cuts` holds only the keyframes of the first pass: a draft,
    // drawn fainter, that the decode pass replaces.
    Q_PROPERTY(bool provisional READ provisional NOTIFY cutsChanged)
    // 0-1 per bucket of activityBucketSeconds from the start of the file.
    Q_PROPERTY(QList<qreal> activity READ activity NOTIFY activityChanged)
    Q_PROPERTY(qreal activityBucketSeconds READ activityBucketSeconds
                   NOTIFY activityChanged)

    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    // What decoded the current result: "vaapi", "d3d11va", "software"…
    Q_PROPERTY(QString decoder READ decoder NOTIFY statusChanged)

public:
    explicit SceneManager(QObject *parent = nullptr);
    ~SceneManager() override;

    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);
    QString decoderMode() const { return m_decoderMode; }
    void setDecoderMode(const QString &mode);
    QString cpuUse() const { return m_cpuUse; }
    void setCpuUse(const QString &use);
    QString sensitivity() const { return m_sensitivity; }
    void setSensitivity(const QString &sensitivity);

    QList<qreal> cuts() const { return m_cuts; }
    bool provisional() const { return m_provisional; }
    QList<qreal> activity() const { return m_activity; }
    qreal activityBucketSeconds() const { return m_bucketSeconds; }
    bool busy() const { return m_busy; }
    int progress() const { return m_progress; }
    QString status() const { return m_status; }
    QString decoder() const { return m_decoder; }

    // Scans `mediaPath`, or reads it from the cache. A second call for the file
    // already loaded or loading does nothing.
    Q_INVOKABLE void load(const QString &mediaPath);
    Q_INVOKABLE void clear();
    // Forgets the cached scan of the current file and scans it again, with the
    // decoder settings as they are now.
    Q_INVOKABLE void rescan();

    // The first cut after `seconds`, or -1.
    Q_INVOKABLE qreal nextCut(qreal seconds) const;
    // The last cut clearly before `seconds`, or -1. "Clearly", so a second
    // press after landing on a cut moves to the one before it.
    Q_INVOKABLE qreal previousCut(qreal seconds) const;

    // Tests use a temporary directory. Call before load().
    void setCacheDirectory(const QString &directory);
    // The decoder thread count each cpuUse value maps to. 0 means every core.
    static int threadsFor(const QString &cpuUse);

signals:
    void enabledChanged();
    void decoderModeChanged();
    void cpuUseChanged();
    void sensitivityChanged();
    void cutsChanged();
    void activityChanged();
    void busyChanged();
    void progressChanged();
    void statusChanged();
    // The scan finished, from the cache or not. The harness waits on it.
    void scanned();

    void scanRequested(const QString &mediaPath, int requestId,
                       const SceneScanOptions &options);
    void forgetRequested(const QString &mediaPath);

private slots:
    void onKeyframes(int requestId, const QVector<double> &seconds);
    void onProgress(int requestId, int percent);
    void onFinished(int requestId, const SceneFrames &frames, const QString &decoder,
                    bool fromCache);
    void onFailed(int requestId, const QString &reason);

private:
    void start();
    void cancel();
    void deriveCuts();
    void setBusy(bool busy);
    void setStatus(const QString &status);
    void setCuts(const QList<qreal> &cuts, bool provisional);

    QThread m_thread;
    SceneScanner *m_worker = nullptr;
    int m_requestId = 0;

    bool m_enabled = true;
    QString m_decoderMode = QStringLiteral("auto");
    QString m_cpuUse = QStringLiteral("balanced");
    QString m_sensitivity = QStringLiteral("standard");

    QString m_path;
    bool m_fromCache = false;
    SceneFrames m_frames;
    QList<qreal> m_cuts;
    bool m_provisional = false;
    QList<qreal> m_activity;
    qreal m_bucketSeconds = 0;
    bool m_busy = false;
    int m_progress = 0;
    QString m_status;
    QString m_decoder;
};
