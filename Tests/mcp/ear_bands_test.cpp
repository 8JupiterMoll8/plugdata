// Unit tests for ai.ear's band math (Source/Mcp/McpEarBands.h): JUCE-free, run by scripts/test-bridge-safety.sh.
#include "../../Source/Mcp/McpEarBands.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <thread>
#include <vector>

static int failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

using namespace mcp::ear;

namespace {

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

// Feeds `seconds` of a sine (amp, hz) on `channels` identical channels, in blocks; the clock moves 1 ms per 48 samples.
void feedSine(EarBands& ear, double hz, float amp, double seconds, int channels = 2, double rate = kRate, double phase0 = 0.0)
{
    int const total = static_cast<int>(seconds * rate);
    std::vector<float> buf(static_cast<std::size_t>(kBlock));
    std::vector<float const*> ptrs(static_cast<std::size_t>(channels), buf.data());
    double phase = phase0;
    double const inc = 2.0 * 3.14159265358979323846 * hz / rate;
    for (int done = 0; done < total; done += kBlock) {
        for (int i = 0; i < kBlock; ++i) {
            buf[static_cast<std::size_t>(i)] = static_cast<float>(amp * std::sin(phase));
            phase += inc;
        }
        ear.process(ptrs.data(), channels, kBlock, rate, static_cast<std::uint32_t>((done + kBlock) * 1000.0 / rate));
    }
}

int loudestBand(Frame const& f)
{
    int best = 0;
    for (int b = 1; b < kBands; ++b)
        if (f.bandDb[static_cast<std::size_t>(b)] > f.bandDb[static_cast<std::size_t>(best)]) best = b;
    return best;
}

void testOffDoesNothing()
{
    std::printf("off: no frames, no work\n");
    EarBands ear;
    Frame f;
    CHECK(!ear.latest(f));
    feedSine(ear, 1000.0, 0.5f, 0.5);
    CHECK(!ear.latest(f)); // never switched on
}

void testEachBandFindsItsTone()
{
    std::printf("a tone at each centre lights its own band\n");
    for (int b = 0; b < kBands; ++b) {
        EarBands ear;
        ear.setEnabled(true);
        feedSine(ear, kCentresHz[static_cast<std::size_t>(b)], 0.5f, 0.6);
        Frame f;
        CHECK(ear.latest(f));
        CHECK(loudestBand(f) == b);
        // a 0.5 sine: RMS -9.03 dBFS; the band-pass passes its centre at 0 dB
        CHECK(std::fabs(f.bandDb[static_cast<std::size_t>(b)] - (-9.03f)) < 0.6f);
        CHECK(f.peakDb <= -6.0f && f.peakDb > -7.5f); // 8 kHz at 48 kHz: six samples a cycle, the sampled peak is 0.866 of it
        CHECK(std::fabs(f.rmsDb - (-9.03f)) < 0.2f);
        // two octaves away is clearly lower (> 12 dB)
        if (b + 2 < kBands) CHECK(f.bandDb[static_cast<std::size_t>(b + 2)] < f.bandDb[static_cast<std::size_t>(b)] - 12.0f);
        if (b - 2 >= 0) CHECK(f.bandDb[static_cast<std::size_t>(b - 2)] < f.bandDb[static_cast<std::size_t>(b)] - 12.0f);
    }
}

void testSilenceReadsTheFloor()
{
    std::printf("silence: every band at the floor, still measured\n");
    EarBands ear;
    ear.setEnabled(true);
    feedSine(ear, 1000.0, 0.0f, 0.3);
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.number >= 2);
    CHECK(f.peakDb == kFloorDb && f.rmsDb == kFloorDb);
    for (float db : f.bandDb) CHECK(db == kFloorDb);
}

void testCalmRate()
{
    std::printf("calm: at most 10 frames a second, each 100 ms long\n");
    EarBands ear;
    ear.setEnabled(true);
    feedSine(ear, 440.0, 0.2f, 1.0);
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.number >= 9 && f.number <= 10);
    CHECK(f.windowSamples == 4800u);
    CHECK(EarBands::windowFor(44100.0) == 4410);
    CHECK(EarBands::windowFor(0.0) == 0);
}

void testSwitchOnStartsFresh()
{
    std::printf("off then on: the first new frame holds only new sound\n");
    EarBands ear;
    ear.setEnabled(true);
    feedSine(ear, 1000.0, 0.9f, 0.25);
    ear.setEnabled(false);
    feedSine(ear, 1000.0, 0.9f, 0.05); // ignored while off
    ear.setEnabled(true);
    feedSine(ear, 1000.0, 0.0f, 0.11); // one full window of silence
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.peakDb == kFloorDb);
    // the filters were reset: no ringing from the loud tone (a 63 Hz band would ring longest)
    CHECK(f.bandDb[4] < -60.0f);
}

void testNonFiniteAndMono()
{
    std::printf("NaN/inf count as silence; opposite channels never cancel (power per channel); one channel alone reads its own power less 3 dB\n");
    EarBands ear;
    ear.setEnabled(true);
    std::vector<float> a(kBlock), b(kBlock);
    for (int i = 0; i < kBlock; ++i) {
        a[static_cast<std::size_t>(i)] = static_cast<float>(0.5 * std::sin(i * 0.13));
        b[static_cast<std::size_t>(i)] = -a[static_cast<std::size_t>(i)];
    }
    a[3] = std::numeric_limits<float>::quiet_NaN();
    b[3] = std::numeric_limits<float>::infinity();
    float const* ptrs[2] = { a.data(), b.data() };
    for (int n = 0; n < 40; ++n)
        ear.process(ptrs, 2, kBlock, kRate, static_cast<std::uint32_t>(n));
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.peakDb > -6.1f && f.peakDb < -5.9f);
    CHECK(f.rmsDb > -9.3f && f.rmsDb < -8.8f); // anti-phase: the same -9 dB as one channel, not silence
    for (float db : f.bandDb) CHECK(std::isfinite(db));
    {
        EarBands left;
        left.setEnabled(true);
        std::vector<float> l(kBlock), z(kBlock, 0.0f);
        float const* lr[2] = { l.data(), z.data() };
        double ph = 0.0;
        for (int n = 0; n < 40; ++n) {
            for (int i = 0; i < kBlock; ++i) { l[static_cast<std::size_t>(i)] = static_cast<float>(0.5 * std::sin(ph)); ph += 2.0 * 3.14159265358979323846 * 1000.0 / kRate; }
            left.process(lr, 2, kBlock, kRate, static_cast<std::uint32_t>(n));
        }
        Frame g;
        CHECK(left.latest(g));
        CHECK(std::fabs(g.rmsDb - (-12.04f)) < 0.3f);     // -9.03 dB of power on one of two channels: -3 dB in the mean
        CHECK(std::fabs(g.bandDb[4] - (-12.04f)) < 0.7f);
    }
    // null and empty input do nothing
    ear.process(nullptr, 2, kBlock, kRate, 0);
    ear.process(ptrs, 0, kBlock, kRate, 0);
}

void testHighRateAndNyquist()
{
    std::printf("rates: 16 kHz drops the 8 kHz band to the floor; a rate change redesigns\n");
    EarBands ear;
    ear.setEnabled(true);
    feedSine(ear, 4000.0, 0.5f, 0.3, 1, 16000.0);
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.bandDb[7] == kFloorDb);
    CHECK(loudestBand(f) == 6);
    feedSine(ear, 8000.0, 0.5f, 0.3, 1, 96000.0);
    CHECK(ear.latest(f));
    CHECK(loudestBand(f) == 7);
    CHECK(f.windowSamples == 9600u);
}

void testOwners()
{
    std::printf("two owners: one never switches the other's ears off; every switch-on starts fresh (no old ringing)\n");
    EarBands ear;
    ear.want(EarBands::Who::server, true);
    ear.want(EarBands::Who::widget, false); // the pump saw no widget: the server's ears stay on
    CHECK(ear.isEnabled());
    feedSine(ear, 63.0, 0.9f, 0.3);
    // off and on again with NO audio block in between: the generation still resets the filters
    ear.want(EarBands::Who::server, false);
    ear.want(EarBands::Who::server, true);
    feedSine(ear, 63.0, 0.0f, 0.11);
    Frame f;
    CHECK(ear.latest(f));
    CHECK(f.bandDb[0] < -60.0f);
    CHECK(EarBands::windowFor(1.0e12) == kMaxWindow);
    ear.want(EarBands::Who::server, false);
    CHECK(!ear.isEnabled());
}

void testWidgetAtomsAndRules()
{
    std::printf("the widget's atoms, the listen rule, the age\n");
    Frame f;
    f.number = 1234567;
    f.peakDb = -6.2f;
    f.rmsDb = -12.0f;
    for (int b = 0; b < kBands; ++b) f.bandDb[static_cast<std::size_t>(b)] = static_cast<float>(-10 - b);
    auto const a = widgetAtoms(f);
    CHECK(a.size() == 11);
    CHECK(a[0] == 234567.0f);
    CHECK(a[1] == -6.2f && a[2] == -12.0f && a[3] == -10.0f && a[10] == -17.0f);
    CHECK(shouldListen(true, 100, 0));
    CHECK(shouldListen(false, 100, 200));
    CHECK(!shouldListen(false, 200, 200));
    CHECK(ageMs(100, 350) == 250);
    CHECK(ageMs(0xFFFFFF00u, 0x10u) == 0x110); // the counter wrapped
    CHECK(toDb(0.0) == kFloorDb && toDb(std::numeric_limits<double>::quiet_NaN()) == kFloorDb);
    CHECK(std::fabs(toDb(1.0)) < 1e-6f);
}

void testReaderWhileWriting()
{
    std::printf("a reader on another thread never sees a torn frame\n");
    EarBands ear;
    ear.setEnabled(true);
    std::atomic<bool> stop { false };
    std::atomic<int> torn { 0 }, seen { 0 };
    std::thread reader([&] {
        Frame f;
        while (!stop.load()) {
            if (!ear.latest(f)) continue;
            ++seen;
            // the writer alternates a loud and a quiet tone (-0.4 / -20 dBFS peaks); within ONE frame the RMS never tops the
            // peak, so a frame stitched from two windows (a quiet peak, a loud RMS) shows up here
            if (f.rmsDb > f.peakDb + 0.01f) ++torn;
            for (float db : f.bandDb)
                if (db > f.peakDb + 1.0f) ++torn;
        }
    });
    for (int round = 0; round < 60; ++round)
        feedSine(ear, 500.0, (round & 1) ? 0.95f : 0.1f, 0.1);
    stop = true;
    reader.join();
    CHECK(torn.load() == 0);
    Frame last;
    CHECK(seen.load() > 0 || ear.latest(last));
}

} // namespace

int main()
{
    testOffDoesNothing();
    testEachBandFindsItsTone();
    testSilenceReadsTheFloor();
    testCalmRate();
    testSwitchOnStartsFresh();
    testNonFiniteAndMono();
    testHighRateAndNyquist();
    testOwners();
    testWidgetAtomsAndRules();
    testReaderWhileWriting();
    if (failures) {
        std::printf("ear_bands_test: %d FAILED\n", failures);
        return 1;
    }
    std::printf("ear_bands_test: all passed\n");
    return 0;
}
