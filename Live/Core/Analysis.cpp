#include "Analysis.h"
#include <cmath>

namespace shedlive
{

namespace
{
constexpr double hopSec = 0.005;   // 5 ms onset frames

struct Mix
{
    double sampleRate = 48000.0;
    std::vector<float> samples;     // mono, high-passed (hats, snare, pick attack)
    std::vector<float> low;         // mono, low-passed (kick, bass)
    std::vector<float> raw;         // mono, as is
};

bool readMix (juce::AudioFormatManager& fm, const juce::Array<juce::File>& files, double maxSeconds,
              Mix& mix, juce::String& note)
{
    for (auto& f : files)
    {
        std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
        if (r == nullptr)
        {
            note << "can't read " << f.getFileName() << "; ";
            continue;
        }
        if (mix.samples.empty())
            mix.sampleRate = r->sampleRate;

        // different rates: just step through at the mix rate (good enough for onsets)
        const double step = r->sampleRate / mix.sampleRate;
        const auto n = (int) juce::jmin ((juce::int64) (maxSeconds * mix.sampleRate),
                                         (juce::int64) ((double) r->lengthInSamples / step));
        if (n <= 0) continue;

        juce::AudioBuffer<float> buf ((int) juce::jmin (2u, r->numChannels), (int) std::ceil (n * step) + 2);
        buf.clear();
        r->read (&buf, 0, buf.getNumSamples(), 0, true, buf.getNumChannels() > 1);

        if ((int) mix.samples.size() < n)
            mix.samples.resize ((size_t) n, 0.0f);
        for (int i = 0; i < n; ++i)
        {
            const int src = (int) (i * step);
            float v = 0;
            for (int c = 0; c < buf.getNumChannels(); ++c)
                v += buf.getSample (c, src);
            mix.samples[(size_t) i] += v;
        }
    }

    mix.raw = mix.samples;

    // one-pole low-pass (~150 Hz) for the kick/bass picture
    mix.low.resize (mix.samples.size());
    const float a = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 150.0 / mix.sampleRate);
    float y = 0;
    for (size_t i = 0; i < mix.samples.size(); ++i)
        mix.low[i] = y = (1.0f - a) * mix.samples[i] + a * y;

    // first difference = cheap high-pass: transients pop, sustained pads don't
    for (size_t i = mix.samples.size(); i-- > 1;)
        mix.samples[i] -= mix.samples[i - 1];
    return mix.samples.size() > (size_t) (mix.sampleRate * 2.0);
}

double interp (const std::vector<float>& env, double frame)
{
    if (frame < 0) return 0;
    const auto i = (size_t) frame;
    if (i + 1 >= env.size()) return 0;
    const double t = frame - (double) i;
    return env[i] * (1.0 - t) + env[i + 1] * t;
}

std::vector<float> bandEnvelope (const std::vector<float>& sig, double sampleRate)
{
    const int hop = juce::jmax (1, (int) std::lround (sampleRate * hopSec));
    const size_t frames = sig.size() / (size_t) hop;
    std::vector<double> raw (frames, 0.0);
    double maxE = 0;
    for (size_t f = 0; f < frames; ++f)
    {
        double e = 0;
        for (int i = 0; i < hop; ++i)
        {
            const double x = sig[f * (size_t) hop + (size_t) i];
            e += x * x;
        }
        raw[f] = e / hop;
    }
    // 20 ms trailing window: smooths out the ripple of sustained notes, but a hit still
    // shows up in the frame where it starts
    for (size_t f = frames; f-- > 0;)
    {
        double e = 0;
        for (size_t k = 0; k < 4 && k <= f; ++k) e += raw[f - k];
        raw[f] = e / (double) juce::jmin ((size_t) 4, f + 1);
        maxE = juce::jmax (maxE, raw[f]);
    }
    // floor 40 dB under the loudest frame, so quiet stuff fading in from silence doesn't look like a hit
    std::vector<float> energy (frames, 0.0f);
    for (size_t f = 0; f < frames; ++f)
        energy[f] = (float) std::log10 (maxE * 1e-4 + raw[f]);

    std::vector<float> flux (frames, 0.0f);
    const float floorE = (float) std::log10 (maxE * 1e-4);
    for (size_t f = 0; f < frames; ++f)
        flux[f] = juce::jmax (0.0f, energy[f] - (f > 0 ? energy[f - 1] : floorE));

    // remove the slowly moving average so only real jumps count
    const int w = (int) (0.25 / hopSec);
    std::vector<float> out (frames, 0.0f);
    double acc = 0;
    for (size_t f = 0; f < frames; ++f)
    {
        // mean of the frames *before* this one, so the very first hit in a file still counts
        const double mean = f == 0 ? 0.0 : acc / juce::jmin ((double) w, (double) f);
        out[f] = (float) juce::jmax (0.0, flux[f] - mean);
        acc += flux[f];
        if (f >= (size_t) w) acc -= flux[f - (size_t) w];
    }
    return out;
}

// low band + high band, each normalised, so the kick counts as much as the hats
std::vector<float> onsetEnvelope (const Mix& mix)
{
    auto hi = bandEnvelope (mix.samples, mix.sampleRate);
    auto lo = bandEnvelope (mix.low, mix.sampleRate);
    auto norm = [] (std::vector<float>& v)
    {
        auto sorted = v;
        std::sort (sorted.begin(), sorted.end());
        const float ref = sorted.empty() ? 1.0f : juce::jmax (1e-6f, sorted[sorted.size() * 99 / 100]);
        for (auto& x : v) x = juce::jmin (1.5f, x / ref);
    };
    norm (hi); norm (lo);
    const size_t n = juce::jmin (hi.size(), lo.size());
    std::vector<float> out (n);
    for (size_t i = 0; i < n; ++i)
        out[i] = hi[i] + 1.5f * lo[i];   // downbeats tend to live in the low end
    return out;
}

// comb score of a beat grid (period in frames) at its best phase
double gridScore (const std::vector<float>& env, double period, double& bestPhase)
{
    double best = -1;
    for (double phase = 0; phase < period; phase += 0.5)
    {
        double s = 0;
        for (double f = phase; f < (double) env.size(); f += period)
            s += interp (env, f);
        if (s > best) { best = s; bestPhase = phase; }
    }
    return best;
}

double detectBpm (const std::vector<float>& env)
{
    // autocorrelation over 50..220 BPM, with a soft preference for ~120 so it
    // doesn't wander off to a half or double tempo without a reason
    const int minLag = (int) (60.0 / 220.0 / hopSec), maxLag = (int) (60.0 / 50.0 / hopSec);
    double best = -1, bestLag = 0;
    std::vector<double> ac ((size_t) maxLag * 2 + 2, 0.0);
    for (int lag = minLag; lag <= maxLag * 2 && lag < (int) env.size(); ++lag)
    {
        double s = 0;
        for (size_t i = (size_t) lag; i < env.size(); ++i)
            s += (double) env[i] * env[i - (size_t) lag];
        ac[(size_t) lag] = s / (double) (env.size() - (size_t) lag);
    }
    for (int lag = minLag; lag <= maxLag; ++lag)
    {
        const double bpm = 60.0 / (lag * hopSec);
        const double prior = std::exp (-0.5 * std::pow (std::log2 (bpm / 120.0) / 0.9, 2.0));
        double score = 0;   // the beat period and its multiples should all line up
        for (int m = 1; m <= 4; ++m)
            score += ac[(size_t) juce::jmin ((int) ac.size() - 1, lag * m)] / m;
        score *= prior;
        if (score > best) { best = score; bestLag = lag; }
    }
    if (bestLag <= 0) return 0;

    // parabolic refinement around the peak
    const auto L = (size_t) bestLag;
    if (L > 0 && L + 1 < ac.size())
    {
        const double a = ac[L - 1], b = ac[L], c = ac[L + 1];
        const double d = a - 2 * b + c;
        if (std::abs (d) > 1e-12)
            bestLag += juce::jlimit (-0.5, 0.5, 0.5 * (a - c) / d);
    }
    return 60.0 / (bestLag * hopSec);
}

// Best phase of a beat grid, then the grid point at the first real onset.
double findBarOne (const std::vector<float>& env, const Mix& mix, double beatSec)
{
    const double period = beatSec / hopSec;
    double bestPhase = 0;
    gridScore (env, period, bestPhase);

    // strength on each grid line (a couple of frames either side)
    std::vector<float> line;
    for (double f = bestPhase; f < (double) env.size(); f += period)
    {
        float m = 0;
        for (int d = -2; d <= 2; ++d)
            m = juce::jmax (m, (float) interp (env, f + d));
        line.push_back (m);
    }
    if (line.empty()) return 0.0;
    auto sorted = line;
    std::sort (sorted.begin(), sorted.end());
    const float typical = sorted[sorted.size() * 3 / 4];   // a normal beat once the band is going
    const float thresh = typical * 0.35f;

    // bar 1 = first grid line where the beat really starts: it and at least 3 of the next 4 lines are hits.
    // A lone pad swell or a pickup note before the downbeat doesn't count.
    size_t k = 0;
    for (; k < line.size(); ++k)
    {
        if (line[k] < thresh) continue;
        int hits = 0;
        for (size_t j = k + 1; j <= k + 4 && j < line.size(); ++j)
            if (line[j] >= thresh) ++hits;
        if (hits >= 3) break;
    }
    if (k >= line.size()) k = 0;
    double t = (bestPhase + (double) k * period) * hopSec;

    // refine to the sample on the raw mix: where the level jumps above what was ringing just before
    const auto sr = mix.sampleRate;
    const auto& x = mix.raw;
    auto idx = [&] (double sec) { return (size_t) juce::jlimit (0.0, (double) x.size(), sec * sr); };
    auto maxAbs = [&] (double a, double b)
    {
        float m = 0;
        for (auto i = idx (a); i < idx (b); ++i)
            m = juce::jmax (m, std::abs (x[i]));
        return m;
    };
    const float before = maxAbs (t - 0.040, t - 0.012);
    const float peak = maxAbs (t - 0.012, t + 0.020);
    if (peak > before * 1.2f)
    {
        const float th = before + 0.3f * (peak - before);
        for (auto i = idx (t - 0.012); i < idx (t + 0.020); ++i)
            if (std::abs (x[i]) >= th)
            {
                // walk back to where this hit actually leaves the floor
                while (i > 0 && std::abs (x[i - 1]) > before && std::abs (x[i - 1]) < std::abs (x[i]))
                    --i;
                t = (double) i / sr;
                break;
            }
    }
    return juce::jmax (0.0, t);
}
} // namespace

Analysis analyseAudio (juce::AudioFormatManager& fm, const juce::Array<juce::File>& files,
                       double knownBpm, double maxSeconds, double beatsPerBar)
{
    Analysis a;
    Mix mix;
    if (! readMix (fm, files, maxSeconds, mix, a.note))
    {
        a.note << "not enough audio to analyse";
        return a;
    }
    auto env = onsetEnvelope (mix);
    a.bpm = knownBpm > 0 ? knownBpm : detectBpm (env);
    if (a.bpm <= 0)
    {
        a.note << "couldn't find a steady beat";
        return a;
    }
    if (knownBpm <= 0)
    {
        // autocorrelation gets close; a fine comb search nails it (a small error drifts over a minute)
        double best = -1, bestBpm = a.bpm, ph = 0;
        for (double b = a.bpm * 0.985; b <= a.bpm * 1.015; b += 0.01)
        {
            const double sc = gridScore (env, 60.0 / b / hopSec, ph);
            if (sc > best) { best = sc; bestBpm = b; }
        }
        // musicians record at round-ish tempos: snap to 0.5 BPM if that's essentially as good
        const double snapped = std::round (bestBpm * 2.0) / 2.0;
        if (gridScore (env, 60.0 / snapped / hopSec, ph) >= best * 0.995)
            bestBpm = snapped;
        a.bpm = bestBpm;
    }
    // bar 1 is near the top; fitting the grid to just the first ~25 s keeps later tempo changes out of it
    auto head = env;
    head.resize (juce::jmin (head.size(), (size_t) (25.0 / hopSec)));
    a.startOffsetSec = findBarOne (head, mix, 60.0 / a.bpm);

    // Intro-safe: the beat-finder lands where the groove starts. If there's real audio before
    // that (a pad intro, an unaccompanied riff), walk bar 1 back by whole bars so nothing gets cut.
    {
        const auto& x = mix.raw;
        float peak = 0;
        for (auto v : x) peak = juce::jmax (peak, std::abs (v));
        size_t first = 0;
        while (first < x.size() && std::abs (x[first]) < peak * 0.02f) ++first;
        const double firstAudio = (double) first / mix.sampleRate;
        const double beatSec = 60.0 / a.bpm, barSec = beatSec * juce::jmax (1.0, beatsPerBar);
        if (first < x.size() && firstAudio < a.startOffsetSec - beatSec * 0.5)
        {
            const int n = (int) std::floor ((a.startOffsetSec - firstAudio + beatSec * 0.25) / barSec);
            if (n > 0)
            {
                a.startOffsetSec -= n * barSec;
                a.barsMovedBack = n;
            }
        }
    }
    a.ok = true;
    return a;
}

} // namespace shedlive
