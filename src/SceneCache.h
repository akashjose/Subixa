// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#pragma once

#include <QtCore/QString>

#include "SceneDetector.h"

// The per-frame scan of one file, kept on disk so a reopen costs nothing.
//
// What is stored is the frame data, not the cuts: the cuts are derived from it
// by a sensitivity the user can change at any time, and a cache of cuts would
// need a rescan for every change of mind. A feature film is about a megabyte.
//
// Validated by the media file's path, size and modification time, as
// SubtitleCache is. Used from the scanner's worker thread only.
class SceneCache
{
public:
    // An empty directory means the user's cache location. Tests pass their own.
    explicit SceneCache(const QString &directory = QString());

    // True on a hit. `decoder` says what produced the entry ("vaapi",
    // "software"), so the status line can still say it on a hit.
    bool load(const QString &mediaPath, SceneFrames *frames, QString *decoder) const;
    // Silent on failure: a cache that cannot be written is a slow reopen.
    void store(const QString &mediaPath, const SceneFrames &frames,
               const QString &decoder) const;
    void remove(const QString &mediaPath) const;

    QString directory() const { return m_directory; }

    static constexpr qint64 MaxBytes = 256LL * 1024 * 1024;

private:
    QString entryPath(const QString &mediaPath) const;
    void prune() const;

    QString m_directory;
};
