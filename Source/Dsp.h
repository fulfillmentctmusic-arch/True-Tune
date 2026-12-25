#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

struct Params { float speed, flex, freedom; int key, scale, mask; bool autoKey; };

struct ScaleDef { const char* name; const char* notes; }; // semitones from root, hex
static const ScaleDef kScales[] = {
 {"Major","024579B"},{"Natural Minor","023578A"},{"Chromatic","0123456789AB"},
 {"Harmonic Minor","023578B"},{"Melodic Minor","023579B"},{"Harmonic Major","024578B"},
 {"Dorian","023579A"},{"Phrygian","013578A"},{"Lydian","024679B"},{"Mixolydian","024579A"},{"Locrian","013568A"},
 {"Major Pentatonic","02479"},{"Minor Pentatonic","0357A"},{"Major Blues","023479"},{"Minor Blues","03567A"},
 {"Whole Tone","02468A"},{"Diminished H-W","0134679A"},{"Diminished W-H","0235689B"},{"Augmented","03478B"},
 {"Double Harmonic","014578B"},{"Hungarian Minor","023678B"},{"Hungarian Major","034679A"},
 {"Neapolitan Major","013579B"},{"Neapolitan Minor","013578B"},{"Phrygian Dominant","014578A"},
 {"Lydian Dominant","024679A"},{"Lydian Augmented","024689B"},{"Altered","013468A"},
 {"Romanian Minor","023679A"},{"Ukrainian Dorian","023679A"},{"Persian","014568B"},{"Enigmatic","01468AB"},
 {"Prometheus","02469A"},{"Bebop Major","0245789B"},{"Bebop Dominant","024579AB"},
 {"Hirajoshi","02378"},{"In Sen","0157A"},{"Iwato","0156A"},{"Yo","02579"},{"Pelog (12-TET)","01378"},
 {"Custom","0"}
};
constexpr int kNumScales = (int)(sizeof(kScales) / sizeof(kScales[0]));
constexpr int kCustom = kNumScales - 1;

inline int scaleMask(int key, int scale, int custom) {
    if (scale == kCustom) return custom ? custom : 0xFFF;
    int m = 0;
    for (const char* p = kScales[scale].notes; *p; ++p)
        m |= 1 << (*p <= '9' ? *p - '0' : *p - 'A' + 10);
    return ((m << key) | (m >> (12 - key))) & 0xFFF;
}

class Engine {
public:
    std::atomic<float> inNote{-1.f}, outNote{-1.f};
    std::atomic<int> target{-1}, detKey{0}, detType{2}, activeMask{0xFFF};
    std::atomic<bool> resetKey{false};

    void prepare(double sampleRate) {
        sr = sampleRate;
        W = int(sr * 0.025); tauMin = int(sr / 1100); tauMax = int(sr / 70);
        hop = int(sr * 0.006); base = int(sr * 0.012);
        ring.assign(size, 0.f); frame.assign(W + tauMax + 1, 0.f); d.assign(tauMax + 1, 1.f);
        w = 0; count = 0; period = sr / 200; rd = -(double)(base + period); fade = 0;
        ratio = ratioGoal = 1; sm = 0; slow = glide = -1; held = -1; voicedTime = 0; detKey = 0; detType = 2;
        std::fill(chroma, chroma + 12, 0.0);
    }
    int latency() const { return base + int(sr * 0.005); }

    float process(float x, const Params& p) {
        ring[w & (size - 1)] = x;
        if (++count >= hop) { count = 0; analyse(p); }
        ratio += (ratioGoal - ratio) * 0.02;
        // Read pointer moves at the pitch ratio and jumps by whole periods, crossfaded.
        rd += ratio;
        double delay = (double)w - rd, lo = base * 0.5 + period * 0.5;
        if (fade > 0) oldRd += ratio;
        else if (delay < lo || delay > lo + period + 16) {
            oldRd = rd;
            rd += delay < lo ? -period : period * std::floor((delay - lo) / period);
            if (rd != oldRd) fade = fadeLen = std::max(16, int(period * 0.5));
        }
        float y = read(rd);
        if (fade > 0) { float g = float(fade--) / fadeLen; y = y * (1 - g) + read(oldRd) * g; }
        ++w;
        return y;
    }

private:
    static constexpr int size = 1 << 16;
    std::vector<float> ring, frame, d;
    double sr = 44100, rd = 0, oldRd = 0, period = 200, ratio = 1, ratioGoal = 1;
    double sm = 0, slow = -1, glide = -1, voicedTime = 0, chroma[12]{};
    long long w = 0;
    int W = 0, tauMin = 0, tauMax = 0, hop = 0, base = 0, count = 0, fade = 0, fadeLen = 1, held = -1;

    float read(double pos) const { // cubic Hermite
        long long i = (long long)std::floor(pos); float t = float(pos - i);
        auto s = [&](long long k) { return ring[(size_t)(k & (size - 1))]; };
        float a = s(i - 1), b = s(i), c = s(i + 1), e = s(i + 2);
        return b + 0.5f * t * (c - a + t * (2*a - 5*b + 4*c - e + t * (3*(b - c) + e - a)));
    }

    double detect() { // YIN, returns Hz or 0
        int n = W + tauMax; double energy = 0;
        for (int i = 0; i < n; ++i) frame[i] = ring[(size_t)((w - n + 1 + i) & (size - 1))];
        for (int i = 0; i < W; ++i) { float v = frame[n - W + i]; energy += v * v; }
        if (energy / W < 1e-5) return 0; // about -50 dBFS
        double sum = 0; d[0] = 1;
        for (int t = 1; t <= tauMax; ++t) {
            float acc = 0;
            for (int i = 0; i < W; ++i) { float q = frame[i] - frame[i + t]; acc += q * q; }
            sum += acc; d[t] = sum > 0 ? float(acc * t / sum) : 1.f;
        }
        for (int t = std::max(2, tauMin); t < tauMax; ++t)
            if (d[t] < 0.15f) {
                while (t + 1 < tauMax && d[t + 1] < d[t]) ++t;
                double a = d[t - 1], b = d[t], c = d[t + 1], den = a - 2*b + c;
                return sr / (t + (den != 0 ? 0.5 * (a - c) / den : 0));
            }
        return 0;
    }

    void updateKey(double m, double dt) {
        if (resetKey.exchange(false)) { std::fill(chroma, chroma + 12, 0.0); voicedTime = 0; detType = 2; }
        double decay = std::exp(-dt / 15.0);
        for (double& c : chroma) c *= decay;
        int n = (int)std::floor(m); double f = m - n;
        chroma[n % 12] += (1 - f) * dt; chroma[(n + 1) % 12] += f * dt;
        voicedTime += dt;
        if (voicedTime < 2.0) return;
        // Krumhansl-Kessler key profiles
        static const double prof[2][12] = {
            {6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88},
            {6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17}};
        double best = -2, current = -2; int bk = 0, bt = 0;
        double mc = 0; for (double c : chroma) mc += c / 12;
        for (int t = 0; t < 2; ++t) {
            double mp = 0; for (double v : prof[t]) mp += v / 12;
            for (int k = 0; k < 12; ++k) {
                double ab = 0, aa = 0, bb = 0;
                for (int i = 0; i < 12; ++i) {
                    double a = chroma[(i + k) % 12] - mc, b = prof[t][i] - mp;
                    ab += a*b; aa += a*a; bb += b*b;
                }
                double r = ab / std::sqrt(aa * bb + 1e-20);
                if (r > best) { best = r; bk = k; bt = t; }
                if (k == detKey && t == detType) current = r;
            }
        }
        if (best < 0.55) detType = 2;                           // unclear: Chromatic
        else if (detType == 2 || best > current + 0.05) { detKey = bk; detType = bt; }
    }

    void analyse(const Params& p) {
        double dt = hop / sr, hz = detect();
        int scale = p.scale, key = p.key;
        if (p.autoKey) { scale = detType; key = detType == 2 ? 0 : detKey.load(); }
        int mask = scaleMask(key, scale, p.mask);
        activeMask = mask;
        if (hz <= 0) { ratioGoal = 1; sm = 0; slow = glide = -1; held = -1; inNote = outNote = -1.f; target = -1; return; }
        period = sr / hz;
        double m = 69 + 12 * std::log2(hz / 440.0);
        updateKey(m, dt);

        int best = -1; double bd = 99;
        for (int n = (int)m - 12; n <= (int)m + 12; ++n)
            if (n >= 0 && (mask >> (n % 12)) & 1 && std::abs(n - m) < bd) { bd = std::abs(n - m); best = n; }
        if (held < 0 || !((mask >> (held % 12)) & 1) || std::abs(held - m) > bd + 0.2) held = best;

        double speed = p.speed / 100.0, flex = p.flex / 100.0, freedom = p.freedom / 100.0;
        if (slow < 0 || std::abs(m - slow) > 0.8) slow = m;
        slow += (m - slow) * (1 - std::exp(-dt / 0.15));       // pitch centre without vibrato
        double glideTau = 0.15 * (1 - flex) * (1 - flex);
        if (glide < 0) glide = slow;
        glide += (held - glide) * (glideTau > 0 ? 1 - std::exp(-dt / glideTau) : 1.0);
        double tau = 0.4 * std::pow(1 - speed, 3.0);
        sm += ((glide - slow) - sm) * (tau > 0 ? 1 - std::exp(-dt / tau) : 1.0);
        // Flex: low values only pull when the singer is already close to the note.
        double window = 0.15 + 1.85 * flex * flex;
        double weight = flex >= 0.999 ? 1.0 : std::clamp((2 * window - std::abs(held - slow)) / window, 0.0, 1.0);
        double corr = weight * (sm - (1 - freedom) * speed * (m - slow));
        ratioGoal = std::clamp(std::pow(2.0, corr / 12), 0.5, 2.0);
        inNote = (float)m; outNote = float(m + corr); target = held;
    }
};
