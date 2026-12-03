// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#pragma once

#include <QtCore/QMetaType>
#include <QtCore/QString>
#include <QtCore/QVector>

#include <cstdint>

// One decoded frame, reduced to what scene detection needs.
//
// `mafd` is the mean absolute frame difference against the previous frame, in
// the units ffmpeg's scdet filter uses (0-100). It is what the scan stores and
// caches. The cut score is derived from it, so a change of sensitivity needs
// no rescan.
struct SceneFrame
{
    qint32 ms = 0;      // on mpv's timeline: the container start is zero
    float mafd = 0.0f;
    bool keyframe = false;
};

using SceneFrames = QVector<SceneFrame>;
Q_DECLARE_METATYPE(SceneFrames)

// How eager the cut picker is. `threshold` alone decides an ordinary frame.
// A frame the encoder made a keyframe needs only `keyframeThreshold`: the
// encoder's own scene detection already voted for a cut there.
struct SceneSensitivity
{
    double threshold = 10.0;
    double keyframeThreshold = 5.0;

    // "fewer", "standard" or "more". Anything else is standard.
    static SceneSensitivity named(const QString &name);
};

// The arithmetic of scene detection, free of decoding and threads so the
// tests can drive it with synthetic frames.
namespace SceneDetector {

// The edge of the greyscale picture the scan compares. Small on purpose: a cut
// changes the whole frame, and noise and grain average out at this size.
inline constexpr int kWidth = 64;
inline constexpr int kHeight = 36;

// Mean absolute difference of two 8-bit greyscale planes, scaled the way
// scdet scales it: sum|a-b| * 100 / (pixels * 256).
float mafd(const std::uint8_t *previous, int previousStride,
           const std::uint8_t *current, int currentStride, int width, int height);

// scdet's score for frame `index`: min(mafd, |mafd - previous mafd|), in
// 0-100. A steady pan has a high mafd but a small change in it, so it scores
// low. A cut has both high.
double score(const SceneFrames &frames, qsizetype index);

// Cut times in seconds, ascending. A frame is a cut when its score passes the
// threshold for its kind and is the highest within two frames either side.
QVector<double> cuts(const SceneFrames &frames, const SceneSensitivity &sensitivity);

// Mean mafd per bucket of `bucketSeconds`, scaled to 0-1 against the 95th
// percentile, so a single flash does not flatten the rest of the film.
QVector<float> activity(const SceneFrames &frames, double bucketSeconds);

} // namespace SceneDetector
