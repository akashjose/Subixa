// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#include "SceneCache.h"

#include "SubtitleCache.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDataStream>
#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QSaveFile>
#include <QtCore/QStandardPaths>

#include <algorithm>

namespace {

// "SCNS". A file that does not start with this is not ours.
constexpr quint32 kMagic = 0x53434E53;
// Bump when the layout changes, or when the scan's output changes for the same
// file: the frame size, the greyscale conversion or the mafd formula.
constexpr quint32 kFormatVersion = 1;
constexpr auto kStreamVersion = QDataStream::Qt_6_0;

// qint32 ms + float mafd + quint8 flag. The count in the file is checked
// against the bytes left before anything is allocated, as SubtitleCache does.
constexpr qint64 kFrameBytes = 4 + 4 + 1;
// Ten hours at 120 fps. Far above any real file.
constexpr qint32 kMaxFrames = 4'320'000;

} // namespace

SceneCache::SceneCache(const QString &directory) : m_directory(directory)
{
    if (m_directory.isEmpty()) {
        m_directory = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
                      + QStringLiteral("/scenes");
    }
}

QString SceneCache::entryPath(const QString &mediaPath) const
{
    const QString absolute = QFileInfo(mediaPath).absoluteFilePath();
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(absolute.toUtf8(), QCryptographicHash::Sha1).toHex());
    return m_directory + QLatin1Char('/') + hash + QStringLiteral(".scenes");
}

bool SceneCache::load(const QString &mediaPath, SceneFrames *frames, QString *decoder) const
{
    if (!frames || mediaPath.isEmpty())
        return false;

    QFile file(entryPath(mediaPath));
    if (!file.open(QIODevice::ReadOnly))
        return false;

    QDataStream in(&file);
    in.setVersion(kStreamVersion);
    in.setFloatingPointPrecision(QDataStream::SinglePrecision);

    quint32 magic = 0;
    quint32 version = 0;
    in >> magic >> version;
    if (in.status() != QDataStream::Ok || magic != kMagic || version != kFormatVersion)
        return false;

    SubtitleSourceStamp stamp;
    in >> stamp.path >> stamp.size >> stamp.modifiedMs;
    if (in.status() != QDataStream::Ok || stamp != SubtitleCache::stampFor(mediaPath))
        return false;

    QString producer;
    qint32 count = 0;
    in >> producer >> count;
    if (in.status() != QDataStream::Ok || count < 0 || count > kMaxFrames
        || qint64(count) * kFrameBytes > file.bytesAvailable())
        return false;

    SceneFrames parsed;
    parsed.reserve(count);
    for (qint32 i = 0; i < count; ++i) {
        SceneFrame frame;
        quint8 key = 0;
        in >> frame.ms >> frame.mafd >> key;
        if (in.status() != QDataStream::Ok)
            return false;
        frame.keyframe = key != 0;
        parsed.append(frame);
    }

    *frames = parsed;
    if (decoder)
        *decoder = producer;
    return true;
}

void SceneCache::store(const QString &mediaPath, const SceneFrames &frames,
                       const QString &decoder) const
{
    if (mediaPath.isEmpty() || !QDir().mkpath(m_directory))
        return;

    QSaveFile file(entryPath(mediaPath));
    if (!file.open(QIODevice::WriteOnly))
        return;

    QDataStream out(&file);
    out.setVersion(kStreamVersion);
    // Single precision, so the 4 bytes per value that kFrameBytes counts on are
    // what is written.
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);

    const SubtitleSourceStamp stamp = SubtitleCache::stampFor(mediaPath);
    out << kMagic << kFormatVersion << stamp.path << stamp.size << stamp.modifiedMs
        << decoder << qint32(frames.size());
    for (const SceneFrame &frame : frames)
        out << frame.ms << frame.mafd << quint8(frame.keyframe ? 1 : 0);

    if (out.status() != QDataStream::Ok) {
        file.cancelWriting();
        return;
    }
    if (file.commit())
        prune();
}

void SceneCache::remove(const QString &mediaPath) const
{
    if (!mediaPath.isEmpty())
        QFile::remove(entryPath(mediaPath));
}

void SceneCache::prune() const
{
    QDir dir(m_directory);
    QFileInfoList entries =
        dir.entryInfoList({QStringLiteral("*.scenes")}, QDir::Files | QDir::Readable);

    qint64 total = 0;
    for (const QFileInfo &info : std::as_const(entries))
        total += info.size();
    if (total <= MaxBytes)
        return;

    std::sort(entries.begin(), entries.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() < b.lastModified();
    });
    for (const QFileInfo &info : std::as_const(entries)) {
        if (total <= MaxBytes)
            break;
        const qint64 size = info.size();
        if (QFile::remove(info.absoluteFilePath()))
            total -= size;
    }
}
