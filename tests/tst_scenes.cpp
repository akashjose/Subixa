// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Akash Jose

// Scene detection: the arithmetic on synthetic frames, the cache, and real
// scans of cuts.mkv, whose cuts are at 2, 4 and 6 s by construction.
//
// The real scans run both decoder paths. "auto" takes the graphics card where
// there is one and falls back where there is not, so on a CI runner with no
// card it exercises the fallback, which is the path a user without one gets.

#include <QtTest>

#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>

#include "SceneCache.h"
#include "SceneDetector.h"
#include "SceneManager.h"
#include "SceneScanner.h"

namespace {

const QString kCuts = QStringLiteral(SUBIXA_TESTDATA_DIR "/cuts.mkv");
const QString kShifted = QStringLiteral(SUBIXA_TESTDATA_DIR "/cuts-shifted.mkv");
const QVector<double> kExpected = {2.0, 4.0, 6.0};
// One frame at 25 fps.
constexpr double kFrame = 0.04;

SceneFrames framesWithMafd(const QVector<float> &mafd, const QSet<int> &keyframes = {})
{
    SceneFrames frames;
    for (int i = 0; i < mafd.size(); ++i)
        frames.append({qint32(i * 40), mafd.at(i), keyframes.contains(i)});
    return frames;
}

void compareCuts(const QVector<double> &actual)
{
    QVERIFY2(actual.size() == kExpected.size(),
             qPrintable(QStringLiteral("expected 3 cuts, got %1").arg(actual.size())));
    for (int i = 0; i < kExpected.size(); ++i) {
        QVERIFY2(std::abs(actual.at(i) - kExpected.at(i)) <= kFrame + 1e-6,
                 qPrintable(QStringLiteral("cut %1 at %2 s").arg(i).arg(actual.at(i))));
    }
}

} // namespace

class TstScenes : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void mafdUsesScdetScale();
    void steadyMotionScoresLow();
    void keyframeLowersTheBar();
    void oneMarkPerCut();
    void sensitivityNames();
    void activityIgnoresOneFlash();

    void cacheRoundTrips();
    void cacheMissesWhenTheFileChanges();
    void cacheRejectsGarbage();

    void softwareScanFindsTheCuts();
    void autoScanFindsTheSameCuts();
    void shiftedFileReadsFromZero();
    void keyframePassComesFirst();

    void managerDerivesCutsWithoutRescanning();

private:
    SceneFrames scan(const QString &path, const QString &decoder, QString *usedDecoder);

    QTemporaryDir m_cacheDir;
};

void TstScenes::initTestCase()
{
    QVERIFY2(QFile::exists(kCuts), "run testdata/make-fixtures.sh");
    QVERIFY2(QFile::exists(kShifted), "run testdata/make-fixtures.sh");
    QVERIFY(m_cacheDir.isValid());
}

void TstScenes::mafdUsesScdetScale()
{
    QByteArray black(64 * 36, char(0));
    QByteArray white(64 * 36, char(255));
    const auto *b = reinterpret_cast<const std::uint8_t *>(black.constData());
    const auto *w = reinterpret_cast<const std::uint8_t *>(white.constData());
    QCOMPARE(SceneDetector::mafd(b, 64, b, 64, 64, 36), 0.0f);
    // 255 * 100 / 256
    QCOMPARE(SceneDetector::mafd(b, 64, w, 64, 64, 36), 99.609375f);
}

void TstScenes::steadyMotionScoresLow()
{
    // A pan changes every frame by the same amount: high mafd, no change in it.
    const SceneFrames frames = framesWithMafd({0, 30, 30, 30, 30, 30, 30});
    for (int i = 2; i < frames.size(); ++i)
        QCOMPARE(SceneDetector::score(frames, i), 0.0);
    QVERIFY(SceneDetector::cuts(frames, SceneSensitivity::named("standard")).size() <= 1);
}

void TstScenes::keyframeLowersTheBar()
{
    // Frame 3 scores 7: under the standard threshold of 10, over the keyframe
    // threshold of 5.
    const QVector<float> mafd = {0, 1, 1, 8, 1, 1, 1};
    const SceneSensitivity standard = SceneSensitivity::named("standard");
    QVERIFY(SceneDetector::cuts(framesWithMafd(mafd), standard).isEmpty());
    const QVector<double> withKey = SceneDetector::cuts(framesWithMafd(mafd, {3}), standard);
    QCOMPARE(withKey.size(), 1);
    QCOMPARE(withKey.first(), 0.12);
}

void TstScenes::oneMarkPerCut()
{
    // A cut that blends over two frames scores on both.
    const SceneFrames frames = framesWithMafd({0, 1, 1, 40, 35, 1, 1, 1});
    const QVector<double> cuts = SceneDetector::cuts(frames, SceneSensitivity::named("more"));
    QCOMPARE(cuts.size(), 1);
    QCOMPARE(cuts.first(), 0.12);
}

void TstScenes::sensitivityNames()
{
    QCOMPARE(SceneSensitivity::named("standard").threshold, 10.0);
    QCOMPARE(SceneSensitivity::named("nonsense").threshold, 10.0);
    QVERIFY(SceneSensitivity::named("fewer").threshold > 10.0);
    QVERIFY(SceneSensitivity::named("more").threshold < 10.0);
}

void TstScenes::activityIgnoresOneFlash()
{
    QVector<float> mafd(100, 2.0f);
    mafd[50] = 100.0f;
    const QVector<float> buckets = SceneDetector::activity(framesWithMafd(mafd), 0.04);
    QVERIFY(!buckets.isEmpty());
    // The ordinary frames are not squashed to nothing by the one flash.
    QCOMPARE(buckets.at(10), 1.0f);
}

void TstScenes::cacheRoundTrips()
{
    QTemporaryDir dir;
    const QString media = dir.filePath("film.mkv");
    QFile f(media);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("not really a film");
    f.close();

    SceneCache cache(dir.filePath("cache"));
    const SceneFrames frames = framesWithMafd({0, 1.5f, 42.25f}, {0, 2});
    cache.store(media, frames, QStringLiteral("vaapi"));

    SceneFrames back;
    QString decoder;
    QVERIFY(cache.load(media, &back, &decoder));
    QCOMPARE(decoder, QStringLiteral("vaapi"));
    QCOMPARE(back.size(), 3);
    QCOMPARE(back.at(2).ms, 80);
    QCOMPARE(back.at(2).mafd, 42.25f);
    QVERIFY(back.at(2).keyframe);
    QVERIFY(!back.at(1).keyframe);
}

void TstScenes::cacheMissesWhenTheFileChanges()
{
    QTemporaryDir dir;
    const QString media = dir.filePath("film.mkv");
    QFile f(media);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("one");
    f.close();

    SceneCache cache(dir.filePath("cache"));
    cache.store(media, framesWithMafd({0, 1}), QStringLiteral("software"));

    QVERIFY(f.open(QIODevice::Append));
    f.write("and more");
    f.close();

    SceneFrames back;
    QVERIFY(!cache.load(media, &back, nullptr));
}

void TstScenes::cacheRejectsGarbage()
{
    QTemporaryDir dir;
    const QString media = dir.filePath("film.mkv");
    QFile f(media);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("x");
    f.close();

    SceneCache cache(dir.filePath("cache"));
    cache.store(media, framesWithMafd({0, 1, 2, 3}), QStringLiteral("software"));
    const QFileInfoList entries =
        QDir(cache.directory()).entryInfoList({QStringLiteral("*.scenes")});
    QCOMPARE(entries.size(), 1);

    // Cut the entry short in the middle of the frames.
    QFile entry(entries.first().absoluteFilePath());
    QVERIFY(entry.open(QIODevice::ReadWrite));
    QVERIFY(entry.resize(entry.size() - 5));
    entry.close();

    SceneFrames back;
    QVERIFY(!cache.load(media, &back, nullptr));
    QVERIFY(back.isEmpty());
}

SceneFrames TstScenes::scan(const QString &path, const QString &decoder,
                            QString *usedDecoder)
{
    SceneScanner scanner;
    scanner.setCacheEnabled(false);
    scanner.setCurrentRequest(1);
    QSignalSpy finished(&scanner, &SceneScanner::finished);
    QSignalSpy failed(&scanner, &SceneScanner::failed);

    SceneScanOptions options;
    options.decoder = decoder;
    options.threads = 2;
    scanner.scan(path, 1, options);  // same thread: the signals are direct

    if (!failed.isEmpty())
        qWarning() << "scan failed:" << failed.first().at(1).toString();
    if (finished.size() != 1)
        return {};
    if (usedDecoder)
        *usedDecoder = finished.first().at(2).toString();
    return finished.first().at(1).value<SceneFrames>();
}

void TstScenes::softwareScanFindsTheCuts()
{
    QString decoder;
    const SceneFrames frames = scan(kCuts, QStringLiteral("software"), &decoder);
    QCOMPARE(decoder, QStringLiteral("software"));
    // 8 s at 25 fps.
    QCOMPARE(frames.size(), 200);
    compareCuts(SceneDetector::cuts(frames, SceneSensitivity::named("standard")));
}

void TstScenes::autoScanFindsTheSameCuts()
{
    QString decoder;
    const SceneFrames frames = scan(kCuts, QStringLiteral("auto"), &decoder);
    qInfo().noquote() << "auto decoded with" << decoder;
    QVERIFY(!decoder.isEmpty());
    QCOMPARE(frames.size(), 200);
    compareCuts(SceneDetector::cuts(frames, SceneSensitivity::named("standard")));
}

void TstScenes::shiftedFileReadsFromZero()
{
    // The container starts an hour in. mpv's clock starts at zero, so the cuts
    // must too, or every click on a mark seeks an hour out (trap 6).
    const SceneFrames frames = scan(kShifted, QStringLiteral("software"), nullptr);
    QVERIFY(!frames.isEmpty());
    QVERIFY(frames.first().ms < 100);
    compareCuts(SceneDetector::cuts(frames, SceneSensitivity::named("standard")));
}

void TstScenes::keyframePassComesFirst()
{
    SceneScanner scanner;
    scanner.setCacheEnabled(false);
    scanner.setCurrentRequest(7);
    QStringList order;
    connect(&scanner, &SceneScanner::keyframesFound, this,
            [&order](int, const QVector<double> &) { order << "keyframes"; });
    connect(&scanner, &SceneScanner::finished, this,
            [&order](int, const SceneFrames &, const QString &, bool) { order << "frames"; });
    SceneScanOptions options;
    options.decoder = QStringLiteral("software");
    scanner.scan(kCuts, 7, options);
    QCOMPARE(order, (QStringList{"keyframes", "frames"}));
}

void TstScenes::managerDerivesCutsWithoutRescanning()
{
    SceneManager manager;
    manager.setCacheDirectory(m_cacheDir.filePath("manager"));
    manager.setDecoderMode(QStringLiteral("software"));
    QSignalSpy scanned(&manager, &SceneManager::scanned);

    manager.load(kCuts);
    QVERIFY(scanned.wait(30000));
    QVERIFY(!manager.provisional());
    QCOMPARE(manager.cuts().size(), 3);
    QVERIFY(manager.status().startsWith(QStringLiteral("3 scene changes")));
    QVERIFY(!manager.activity().isEmpty());

    QCOMPARE(manager.nextCut(0), manager.cuts().at(0));
    QCOMPARE(manager.nextCut(manager.cuts().at(0)), manager.cuts().at(1));
    QCOMPARE(manager.previousCut(manager.cuts().at(1)), manager.cuts().at(0));
    QCOMPARE(manager.previousCut(1.0), -1.0);

    // A change of sensitivity re-derives from the frames in memory: no scan.
    manager.setSensitivity(QStringLiteral("fewer"));
    QVERIFY(!manager.busy());
    QCOMPARE(manager.cuts().size(), 3);

    // The second load of another manager is a cache hit.
    SceneManager again;
    again.setCacheDirectory(m_cacheDir.filePath("manager"));
    QSignalSpy againScanned(&again, &SceneManager::scanned);
    again.load(kCuts);
    QVERIFY(againScanned.wait(10000));
    QVERIFY(again.status().endsWith(QStringLiteral("cached")));
    QCOMPARE(again.cuts(), manager.cuts());
}

QTEST_GUILESS_MAIN(TstScenes)
#include "tst_scenes.moc"
