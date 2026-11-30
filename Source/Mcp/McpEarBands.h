#pragma once
// ai.ear (night item 8, 2026-11-30): Alphi's ears. Eight octave band levels of what leaves the app, at a calm rate.
//
// JUCE-free and header-only (unit test: Tests/mcp/ear_bands_test.cpp, run by scripts/test-bridge-safety.sh).
//
// Threads:
//   * the AUDIO thread is the only writer: process() (McpHost::audioBlockFinished, on the final output, after the output
//     ceiling) runs eight band-pass filters over the channel mean and, every window (100 ms = 10 frames a second at most),
//     publishes one Frame through a seqlock made of atomics. No allocation, no lock, no wait: the writer never retries.
//   * any other thread reads the newest Frame with latest() (bounded retries; false = none yet, or the writer was mid-frame
//     every time) and says who wants the ears with want(Who, on): the widget pump and the server each own one flag, the
//     ears run while either wants them (so one owner never switches the other's off). While off, process() returns after
//     two atomic loads. Every switch-on (an owner going from off to on) bumps a generation: the audio thread then starts
//     from fresh filters and an empty window, so a frame never mixes old and new sound.
//
// What a frame says (measured, never guessed): per band the power of the band-passed signal over the window and over the
// output channels (each channel filtered on its own and the powers averaged: channels never cancel), and the window's peak
// (largest |sample| of any channel) and broadband RMS (mean power over the channels), all in dBFS. Floor kFloorDb.

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace mcp::ear {

constexpr int kBands = 8;
// Octave centres, low to high (Hz). The 8 kHz band reaches ~11 kHz; above it is not heard by this ear (said in the docs).
constexpr std::array<double, kBands> kCentresHz { 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0 };
constexpr double kQ = 1.4142135623730951; // one octave wide
constexpr int kWindowMs = 100;            // one frame per window: at most 10 frames a second
constexpr float kFloorDb = -100.0f;
constexpr int kMaxChannels = 16;          // channels past this are not heard (neither in the bands nor in the peak)
constexpr int kMaxWindow = 1 << 22;       // a window is never longer than this (an absurd rate would overflow an int)

inline float toDb(double linear)
{
    if (!(linear > 1.0e-5)) // also NaN
        return kFloorDb;
    double const db = 20.0 * std::log10(linear);
    return db < kFloorDb ? kFloorDb : static_cast<float>(db);
}

// One RBJ band-pass (constant 0 dB peak gain), transposed direct form II in double.
struct BandPass {
    double b0 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1 = 0.0, z2 = 0.0;
    bool on = false; // false: the centre is too close to Nyquist for this rate (the band reads the floor)

    void design(double centreHz, double rate)
    {
        z1 = z2 = 0.0;
        on = rate > 0.0 && centreHz > 0.0 && centreHz < 0.45 * rate;
        if (!on) {
            b0 = b2 = a1 = a2 = 0.0;
            return;
        }
        double const w0 = 2.0 * 3.14159265358979323846 * centreHz / rate;
        double const alpha = std::sin(w0) / (2.0 * kQ);
        double const a0 = 1.0 + alpha;
        b0 = alpha / a0;
        b2 = -alpha / a0;
        a1 = -2.0 * std::cos(w0) / a0;
        a2 = (1.0 - alpha) / a0;
    }

    double tick(double x)
    {
        double const y = b0 * x + z1;
        z1 = -a1 * y + z2; // b1 = 0
        z2 = b2 * x - a2 * y;
        return y;
    }

    void flushDenormals()
    {
        if (std::fabs(z1) < 1.0e-20) z1 = 0.0;
        if (std::fabs(z2) < 1.0e-20) z2 = 0.0;
    }
};

struct Frame {
    std::uint32_t number = 0;   // 1, 2, 3 ... (0 = none yet)
    std::uint32_t atMs = 0;     // the writer's clock when the window closed (the caller's millisecond counter)
    std::uint32_t windowSamples = 0;
    float peakDb = kFloorDb;
    float rmsDb = kFloorDb;
    std::array<float, kBands> bandDb {};
};

class EarBands {
public:
    EarBands() { clearPublished(); }
    EarBands(EarBands const&) = delete;
    EarBands& operator=(EarBands const&) = delete;

    enum class Who { widget = 0, server = 1 };
    // Any thread: one owner wants the ears on or off. The audio thread resets its filters and window after a switch on.
    void want(Who who, bool on)
    {
        auto& flag = who == Who::widget ? widgetWants : serverWants;
        bool const was = flag.exchange(on, std::memory_order_acq_rel);
        if (on && !was)
            generation.fetch_add(1, std::memory_order_acq_rel);
    }
    bool wants(Who who) const { return (who == Who::widget ? widgetWants : serverWants).load(std::memory_order_acquire); }
    bool isEnabled() const { return wants(Who::widget) || wants(Who::server); }
    // Tests: the old one-switch form (both owners).
    void setEnabled(bool on)
    {
        want(Who::widget, on);
        want(Who::server, on);
    }

    // AUDIO thread only. `channels[c]` for c < numChannels, `numSamples` each. `nowMs` is stamped on a frame that closes here.
    void process(float const* const* channels, int numChannels, int numSamples, double rate, std::uint32_t nowMs)
    {
        if (!isEnabled())
            return;
        std::uint32_t const gen = generation.load(std::memory_order_acquire);
        if (gen != seenGeneration || rate != designedRate) {
            seenGeneration = gen;
            designFor(rate);
        }
        if (!channels || numChannels <= 0 || numSamples <= 0 || windowLength <= 0)
            return;
        int const used = numChannels < kMaxChannels ? numChannels : kMaxChannels;
        if (used != usedChannels) { // the channel count changed: a fresh window, so a frame's mean is over one count
            usedChannels = used;
            designFor(rate);
        }
        double const inv = 1.0 / static_cast<double>(used);
        for (int i = 0; i < numSamples; ++i) {
            double power = 0.0;
            std::array<double, kBands> bandPower {};
            for (int c = 0; c < used; ++c) {
                float const* d = channels[c];
                double v = d ? static_cast<double>(d[i]) : 0.0;
                if (!std::isfinite(v)) v = 0.0;
                double const a = std::fabs(v);
                if (a > winPeak) winPeak = a;
                power += v * v;
                auto& bank = filters[static_cast<std::size_t>(c)];
                for (int b = 0; b < kBands; ++b) {
                    double const y = bank[static_cast<std::size_t>(b)].tick(v);
                    bandPower[static_cast<std::size_t>(b)] += y * y;
                }
            }
            winSumSq += power * inv;
            for (int b = 0; b < kBands; ++b)
                bandSumSq[static_cast<std::size_t>(b)] += bandPower[static_cast<std::size_t>(b)] * inv;
            if (++winCount >= windowLength)
                closeWindow(nowMs);
        }
        for (int c = 0; c < used; ++c)
            for (auto& f : filters[static_cast<std::size_t>(c)])
                f.flushDenormals();
    }

    // Any thread: the newest frame. false = no frame yet (or every try met the writer mid-frame).
    bool latest(Frame& out) const
    {
        for (int attempt = 0; attempt < 16; ++attempt) {
            std::uint32_t const s1 = seq.load(std::memory_order_acquire);
            if (s1 & 1u)
                continue;
            Frame f;
            f.number = pubNumber.load(std::memory_order_relaxed);
            f.atMs = pubAtMs.load(std::memory_order_relaxed);
            f.windowSamples = pubWindow.load(std::memory_order_relaxed);
            f.peakDb = pubPeakDb.load(std::memory_order_relaxed);
            f.rmsDb = pubRmsDb.load(std::memory_order_relaxed);
            for (int b = 0; b < kBands; ++b)
                f.bandDb[static_cast<std::size_t>(b)] = pubBandDb[static_cast<std::size_t>(b)].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) != s1)
                continue;
            if (f.number == 0)
                return false;
            out = f;
            return true;
        }
        return false;
    }

    // The window length in samples for a rate (tests, and the reply's windowMs).
    static int windowFor(double rate)
    {
        if (!(rate > 0.0)) return 0;
        double const n = std::round(rate * kWindowMs / 1000.0);
        if (n < 1.0) return 1;
        return n > static_cast<double>(kMaxWindow) ? kMaxWindow : static_cast<int>(n);
    }

private:
    void designFor(double rate)
    {
        designedRate = rate;
        for (auto& bank : filters)
            for (int b = 0; b < kBands; ++b)
                bank[static_cast<std::size_t>(b)].design(kCentresHz[static_cast<std::size_t>(b)], rate);
        windowLength = windowFor(rate);
        resetWindow();
    }

    void resetWindow()
    {
        winCount = 0;
        winPeak = 0.0;
        winSumSq = 0.0;
        bandSumSq.fill(0.0);
    }

    void closeWindow(std::uint32_t nowMs)
    {
        double const n = static_cast<double>(winCount);
        std::uint32_t const s = seq.load(std::memory_order_relaxed);
        seq.store(s + 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        if (++frames == 0)
            frames = 1; // 0 means "none yet"
        pubNumber.store(frames, std::memory_order_relaxed);
        pubAtMs.store(nowMs, std::memory_order_relaxed);
        pubWindow.store(static_cast<std::uint32_t>(winCount), std::memory_order_relaxed);
        pubPeakDb.store(toDb(winPeak), std::memory_order_relaxed);
        pubRmsDb.store(toDb(std::sqrt(winSumSq / n)), std::memory_order_relaxed);
        for (int b = 0; b < kBands; ++b) {
            auto const i = static_cast<std::size_t>(b);
            pubBandDb[i].store(filters[0][i].on ? toDb(std::sqrt(bandSumSq[i] / n)) : kFloorDb, std::memory_order_relaxed);
        }
        seq.store(s + 2u, std::memory_order_release);
        resetWindow();
    }

    void clearPublished()
    {
        for (auto& b : pubBandDb)
            b.store(kFloorDb, std::memory_order_relaxed);
    }

    std::atomic<bool> widgetWants { false };
    std::atomic<bool> serverWants { false };
    std::atomic<std::uint32_t> generation { 0 };

    // audio thread only
    std::uint32_t seenGeneration = 0;
    int usedChannels = 0;
    double designedRate = 0.0;
    int windowLength = 0;
    int winCount = 0;
    double winPeak = 0.0;
    double winSumSq = 0.0;
    std::array<double, kBands> bandSumSq {};
    std::array<std::array<BandPass, kBands>, kMaxChannels> filters {}; // one bank per channel (made once: ~10 KB)
    std::uint32_t frames = 0;

    // the published frame (seqlock: odd = being written)
    std::atomic<std::uint32_t> seq { 0 };
    std::atomic<std::uint32_t> pubNumber { 0 };
    std::atomic<std::uint32_t> pubAtMs { 0 };
    std::atomic<std::uint32_t> pubWindow { 0 };
    std::atomic<float> pubPeakDb { kFloorDb };
    std::atomic<float> pubRmsDb { kFloorDb };
    std::array<std::atomic<float>, kBands> pubBandDb {};
};

static_assert(std::atomic<float>::is_always_lock_free, "the published frame must be lock-free (audio thread)");
static_assert(std::atomic<std::uint32_t>::is_always_lock_free, "the published frame must be lock-free (audio thread)");
static_assert(std::atomic<bool>::is_always_lock_free, "the switches must be lock-free (audio thread)");

// The frame as the widget hears it on `ai-ear`: `bands <frame> <peakDb> <rmsDb> <b1> .. <b8>` (dB, one decimal is enough).
// Returned as numbers in a fixed array; the caller turns them into Pd atoms.
constexpr int kWidgetAtoms = 3 + kBands;
inline std::array<float, kWidgetAtoms> widgetAtoms(Frame const& f)
{
    std::array<float, kWidgetAtoms> a {};
    a[0] = static_cast<float>(f.number % 1000000u); // fits a Pd float exactly
    a[1] = f.peakDb;
    a[2] = f.rmsDb;
    for (int b = 0; b < kBands; ++b)
        a[static_cast<std::size_t>(3 + b)] = f.bandDb[static_cast<std::size_t>(b)];
    return a;
}

// When the ears listen: a widget is bound to `ai-ear`, or the server asked within its listen time.
inline bool shouldListen(bool widgetBound, std::int64_t nowMs, std::int64_t serverUntilMs)
{
    return widgetBound || nowMs < serverUntilMs;
}

// A frame counts as "measured now" for the server only when it is this fresh.
constexpr std::int64_t kFreshMs = 1000;
inline std::int64_t ageMs(std::uint32_t frameAtMs, std::uint32_t nowMs)
{
    return static_cast<std::int64_t>(static_cast<std::uint32_t>(nowMs - frameAtMs)); // wraps with the counter
}

} // namespace mcp::ear
