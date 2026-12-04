// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#include "SceneManager.h"

#include "SceneScanner.h"

#include <QtCore/QDebug>

#include <algorithm>

namespace {

// The activity strip has about this many bars, whatever the length of the
// file. More than a seek bar has pixels for is wasted work in the Canvas.
constexpr int kActivityBuckets = 480;

} // namespace

SceneManager::SceneManager(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<SceneFrames>("SceneFrames");
    qRegisterMetaType<SceneScanOptions>("SceneScanOptions");
    qRegisterMetaType<QVector<double>>("QVector<double>");

    m_worker = new SceneScanner;  // no parent: it moves to the thread
    m_worker->moveToThread(&m_thread);

    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(this, &SceneManager::scanRequested, m_worker, &SceneScanner::scan);
    connect(this, &SceneManager::forgetRequested, m_worker, &SceneScanner::forget);
    connect(m_worker, &SceneScanner::keyframesFound, this, &SceneManager::onKeyframes);
    connect(m_worker, &SceneScanner::progress, this, &SceneManager::onProgress);
    connect(m_worker, &SceneScanner::finished, this, &SceneManager::onFinished);
    connect(m_worker, &SceneScanner::failed, this, &SceneManager::onFailed);

    m_thread.start();
    // The scan is background work beside playback, and on the software path it
    // can occupy every core. Playback must win any contest for them.
    m_thread.setPriority(QThread::LowPriority);
}

SceneManager::~SceneManager()
{
    m_worker->setCurrentRequest(-1);
    m_thread.quit();
    m_thread.wait();
}

void SceneManager::setCacheDirectory(const QString &directory)
{
    m_worker->setCacheDirectory(directory);
}

int SceneManager::threadsFor(const QString &cpuUse)
{
    if (cpuUse == QLatin1String("full"))
        return 0;
    if (cpuUse == QLatin1String("light"))
        return 2;
    return std::max(2, QThread::idealThreadCount() / 2);
}

void SceneManager::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    emit enabledChanged();
    if (m_enabled) {
        if (!m_path.isEmpty())
            start();
    } else {
        cancel();
        m_frames.clear();
        setCuts({}, false);
        m_activity.clear();
        m_bucketSeconds = 0;
        emit activityChanged();
        setStatus(QString());
    }
}

void SceneManager::setDecoderMode(const QString &mode)
{
    if (m_decoderMode == mode)
        return;
    m_decoderMode = mode;
    emit decoderModeChanged();
}

void SceneManager::setCpuUse(const QString &use)
{
    if (m_cpuUse == use)
        return;
    m_cpuUse = use;
    emit cpuUseChanged();
}

void SceneManager::setSensitivity(const QString &sensitivity)
{
    if (m_sensitivity == sensitivity)
        return;
    m_sensitivity = sensitivity;
    emit sensitivityChanged();
    if (!m_frames.isEmpty())
        deriveCuts();
}

void SceneManager::load(const QString &mediaPath)
{
    if (mediaPath.isEmpty()) {
        clear();
        return;
    }
    if (mediaPath == m_path && (m_busy || !m_frames.isEmpty()))
        return;
    m_path = mediaPath;
    if (m_enabled)
        start();
}

void SceneManager::clear()
{
    cancel();
    m_path.clear();
    m_frames.clear();
    setCuts({}, false);
    m_activity.clear();
    m_bucketSeconds = 0;
    emit activityChanged();
    m_decoder.clear();
    setStatus(QString());
}

void SceneManager::rescan()
{
    if (m_path.isEmpty() || !m_enabled)
        return;
    emit forgetRequested(m_path);
    start();
}

void SceneManager::cancel()
{
    ++m_requestId;
    m_worker->setCurrentRequest(m_requestId);
    setBusy(false);
}

void SceneManager::start()
{
    cancel();
    m_frames.clear();
    setCuts({}, false);
    m_activity.clear();
    m_bucketSeconds = 0;
    emit activityChanged();
    m_decoder.clear();
    m_progress = 0;
    emit progressChanged();
    setStatus(QStringLiteral("finding scene changes…"));
    setBusy(true);

    SceneScanOptions options;
    options.decoder = m_decoderMode;
    options.threads = threadsFor(m_cpuUse);
    emit scanRequested(m_path, m_requestId, options);
}

void SceneManager::onKeyframes(int requestId, const QVector<double> &seconds)
{
    if (requestId != m_requestId)
        return;
    QList<qreal> cuts;
    cuts.reserve(seconds.size());
    // The first keyframe is the start of the file, not a cut.
    for (double s : seconds) {
        if (s > 0.5)
            cuts.append(s);
    }
    setCuts(cuts, true);
}

void SceneManager::onProgress(int requestId, int percent)
{
    if (requestId != m_requestId || m_progress == percent)
        return;
    m_progress = percent;
    emit progressChanged();
    setStatus(QStringLiteral("finding scene changes… %1%").arg(percent));
}

void SceneManager::onFinished(int requestId, const SceneFrames &frames,
                              const QString &decoder, bool fromCache)
{
    if (requestId != m_requestId)
        return;
    m_frames = frames;
    m_decoder = decoder;
    m_fromCache = fromCache;
    setBusy(false);

    const double end = m_frames.isEmpty() ? 0.0 : m_frames.constLast().ms / 1000.0;
    m_bucketSeconds = std::max(0.25, end / kActivityBuckets);
    m_activity.clear();
    const QVector<float> buckets = SceneDetector::activity(m_frames, m_bucketSeconds);
    m_activity.reserve(buckets.size());
    for (float v : buckets)
        m_activity.append(v);
    emit activityChanged();

    deriveCuts();
    emit scanned();
}

void SceneManager::onFailed(int requestId, const QString &reason)
{
    if (requestId != m_requestId)
        return;
    setBusy(false);
    // An audio file has no scenes, and saying so on every song is noise.
    setStatus(reason == QLatin1String("no video") ? QString() : reason);
    if (!reason.isEmpty() && reason != QLatin1String("no video"))
        qInfo().noquote() << "scenes: scan failed:" << reason;
    // Keyframes, if the first pass found any, stay as the draft: they are still
    // better than nothing on a file the decoder could not handle.
    emit scanned();
}

void SceneManager::deriveCuts()
{
    const QVector<double> found =
        SceneDetector::cuts(m_frames, SceneSensitivity::named(m_sensitivity));
    setCuts(QList<qreal>(found.cbegin(), found.cend()), false);
    setStatus(QStringLiteral("%1 scene change%2 · %3%4")
                  .arg(m_cuts.size())
                  .arg(m_cuts.size() == 1 ? QString() : QStringLiteral("s"))
                  .arg(m_decoder)
                  .arg(m_fromCache ? QStringLiteral(" · cached") : QString()));
}

qreal SceneManager::nextCut(qreal seconds) const
{
    const auto it = std::upper_bound(m_cuts.cbegin(), m_cuts.cend(), seconds + 0.05);
    return it == m_cuts.cend() ? -1 : *it;
}

qreal SceneManager::previousCut(qreal seconds) const
{
    auto it = std::lower_bound(m_cuts.cbegin(), m_cuts.cend(), seconds - 0.3);
    if (it == m_cuts.cbegin())
        return -1;
    return *(--it);
}

void SceneManager::setCuts(const QList<qreal> &cuts, bool provisional)
{
    if (m_cuts == cuts && m_provisional == provisional)
        return;
    m_cuts = cuts;
    m_provisional = provisional;
    emit cutsChanged();
}

void SceneManager::setBusy(bool busy)
{
    if (m_busy == busy)
        return;
    m_busy = busy;
    emit busyChanged();
}

void SceneManager::setStatus(const QString &status)
{
    if (m_status == status)
        return;
    m_status = status;
    emit statusChanged();
}
