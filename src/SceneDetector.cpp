// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

#include "SceneDetector.h"

#include <algorithm>
#include <cmath>

SceneSensitivity SceneSensitivity::named(const QString &name)
{
    // Standard is the rule measured against real cuts. "More" finds soft cuts
    // between two dark shots, and also some flashes and fast pans.
    if (name == QLatin1String("fewer"))
        return {14.0, 7.0};
    if (name == QLatin1String("more"))
        return {7.0, 3.0};
    return {10.0, 5.0};
}

namespace SceneDetector {

float mafd(const std::uint8_t *previous, int previousStride,
           const std::uint8_t *current, int currentStride, int width, int height)
{
    if (width <= 0 || height <= 0)
        return 0.0f;
    std::uint64_t sad = 0;
    for (int y = 0; y < height; ++y) {
        const std::uint8_t *a = previous + std::ptrdiff_t(y) * previousStride;
        const std::uint8_t *b = current + std::ptrdiff_t(y) * currentStride;
        for (int x = 0; x < width; ++x)
            sad += std::uint64_t(std::abs(int(a[x]) - int(b[x])));
    }
    return float(double(sad) * 100.0 / (double(width) * height) / 256.0);
}

double score(const SceneFrames &frames, qsizetype index)
{
    if (index <= 0 || index >= frames.size())
        return 0.0;
    const double current = frames.at(index).mafd;
    const double previous = frames.at(index - 1).mafd;
    return std::clamp(std::min(current, std::abs(current - previous)), 0.0, 100.0);
}

QVector<double> cuts(const SceneFrames &frames, const SceneSensitivity &sensitivity)
{
    const qsizetype count = frames.size();
    QVector<double> scores(count);
    for (qsizetype i = 0; i < count; ++i)
        scores[i] = score(frames, i);

    QVector<double> out;
    for (qsizetype i = 1; i < count; ++i) {
        const double s = scores.at(i);
        const double needed = frames.at(i).keyframe ? sensitivity.keyframeThreshold
                                                    : sensitivity.threshold;
        if (s <= 0.0 || s < needed)
            continue;
        // A cut that lands across two frames scores on both. Keep the peak
        // only. On a tie the earlier frame wins, so one cut gives one mark.
        bool peak = true;
        for (qsizetype j = std::max<qsizetype>(1, i - 2);
             j <= std::min(count - 1, i + 2) && peak; ++j) {
            if (j == i)
                continue;
            if (scores.at(j) > s || (scores.at(j) == s && j < i))
                peak = false;
        }
        if (peak)
            out.append(frames.at(i).ms / 1000.0);
    }
    return out;
}

QVector<float> activity(const SceneFrames &frames, double bucketSeconds)
{
    if (frames.isEmpty() || bucketSeconds <= 0.0)
        return {};

    const double end = frames.constLast().ms / 1000.0;
    const qsizetype buckets = std::max<qsizetype>(1, qsizetype(std::ceil(end / bucketSeconds)));
    QVector<double> sum(buckets, 0.0);
    QVector<int> n(buckets, 0);
    for (const SceneFrame &frame : frames) {
        const qsizetype b = std::clamp<qsizetype>(
            qsizetype(frame.ms / 1000.0 / bucketSeconds), 0, buckets - 1);
        sum[b] += frame.mafd;
        ++n[b];
    }

    QVector<float> out(buckets, 0.0f);
    QVector<float> sorted;
    sorted.reserve(buckets);
    for (qsizetype b = 0; b < buckets; ++b) {
        out[b] = n.at(b) > 0 ? float(sum.at(b) / n.at(b)) : 0.0f;
        sorted.append(out.at(b));
    }
    std::sort(sorted.begin(), sorted.end());
    const float ceiling = sorted.at(std::min<qsizetype>(buckets - 1, qsizetype(buckets * 0.95)));
    if (ceiling <= 0.0f)
        return QVector<float>(buckets, 0.0f);
    for (float &v : out)
        v = std::min(1.0f, v / ceiling);
    return out;
}

} // namespace SceneDetector
