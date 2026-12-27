#pragma once
// Included by UI.h after Shared and the colours.
inline void presetDialog(juce::AudioProcessorValueTreeState& s, std::unique_ptr<juce::FileChooser>& fc, bool save)
{
    fc = std::make_unique<juce::FileChooser>(save ? "Save preset" : "Load preset",
         juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.metreal");
    int flags = juce::FileBrowserComponent::canSelectFiles
              | (save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting
                      : juce::FileBrowserComponent::openMode);
    fc->launchAsync(flags, [&s, save](const juce::FileChooser& c) {
        auto f = c.getResult();
        if (f == juce::File()) return;
        if (save) { if (auto x = s.copyState().createXml()) x->writeTo(f.withFileExtension("metreal")); }
        else if (auto x = juce::XmlDocument::parse(f))
            if (x->hasTagName(s.state.getType().toString())) s.replaceState(juce::ValueTree::fromXml(*x));
    });
}

struct Profile { const char* name; float cut, b[5], shelf, air, mid, drive; int mode; float deess, ratio; };
static const Profile profiles[5] = {
    { "Crispy Air",      90,  { -2, -1, 0, 0, 1 },      3, 55, 25, 10, 0, 5, 2.0f },
    { "Pop Radio",       100, { -3, -1, 0, 2.5f, 2 },   2, 40, 45, 25, 2, 5, 3.0f },
    { "Classic Warm",    70,  { 0, 1.5f, 1, -1.5f, -1 }, 0, 20, 15, 35, 1, 3, 1.5f },
    { "De-Ess Balanced", 85,  { -1.5f, 0, 0, -1, 0 },   0, 20, 20, 0,  0, 8, 2.0f },
    { "Deep Vocal",      50,  { 1.5f, 2, 0, 0, 0 },     1, 25, 20, 20, 1, 3, 2.0f } };

class Drawer : public juce::Component, private juce::Timer
{
public:
    Drawer(juce::AudioProcessorValueTreeState& st, Shared& sh) : s(st), m(sh)
    {
        for (int i = 0; i < 5; ++i) {
            pick[i].setButtonText(profiles[i].name);
            pick[i].setBounds(250, 50 + i * 44, 190, 34);
            pick[i].onClick = [this, i] { chosen = i; for (int k = 0; k < 5; ++k) pick[k].setToggleState(k == i, juce::dontSendNotification); };
            addChildComponent(pick[i]);
        }
        pick[0].setToggleState(true, juce::dontSendNotification);
        add(apply, "APPLY PROFILE", 16, 130); add(cancel, "CANCEL", 156, 90); add(save, "SAVE PRESET", 256, 130);
        add(again, "RE-ANALYZE", 16, 130); again.setTopLeftPosition(16, 330);
        apply.onClick = [this] { applyProfile(); close(); };
        cancel.onClick = [this] { close(); };
        save.onClick = [this] { presetDialog(s, chooser, true); };
        again.onClick = [this] { start(); };
    }
    void start()
    {
        done = false; message = {};
        show();
        setVisible(true); toFront(false);
        if (m.cap.empty()) message = "Audio engine is not running.";
        else { m.capPos = 0; startTimerHz(10); }
        repaint();
    }
    void paint(juce::Graphics& g) override
    {
        g.fillAll(raised);
        g.setColour(cyan); g.drawRect(getLocalBounds(), 1);
        g.setColour(ink); g.setFont(15.0f);
        g.drawText("VOCAL ANALYSIS & TARGET PROFILE", 16, 12, 400, 22, juce::Justification::centredLeft);
        g.setFont(13.0f);
        if (! done) {
            const float p = m.cap.empty() ? 0.0f : juce::jmax(0, m.capPos.load()) / (float) m.cap.size();
            g.drawFittedText(message.isNotEmpty() ? message : "Play the vocal now. Listening... " + juce::String((int) (p * 100)) + "%",
                             16, 60, 220, 60, juce::Justification::topLeft, 4);
            g.setColour(panel); g.fillRect(16, 140, 220, 8);
            g.setColour(cyan); g.fillRect(16, 140, (int) (220 * p), 8);
        } else g.drawFittedText(message, 16, 50, 225, 260, juce::Justification::topLeft, 14);
    }
private:
    void add(juce::TextButton& b, const char* t, int x, int w) { b.setButtonText(t); b.setBounds(x, 374, w, 32); addAndMakeVisible(b); }
    void show() { for (auto& b : pick) b.setVisible(done); apply.setVisible(done); save.setVisible(done); again.setVisible(done); }
    void close() { stopTimer(); m.capPos = -1; setVisible(false); }
    void timerCallback() override
    {
        if (m.capPos.load() >= (int) m.cap.size()) { stopTimer(); analyze(); m.capPos = -1; done = true; show(); }
        repaint();
    }
    void analyze()
    {
        static constexpr int N = 4096;
        const double sr = m.sr;
        juce::dsp::FFT fft(12);
        std::vector<float> d(N * 2), sibs;
        std::vector<double> P(N / 2, 1.0e-12), pitches;
        double sq = 0, peak = 1.0e-9;
        for (float x : m.cap) { sq += x * x; peak = juce::jmax(peak, (double) std::abs(x)); }
        int frames = 0, sibilant = 0;
        auto bin = [sr](double f) { return juce::jlimit(1, N / 2 - 1, (int) (f * N / sr)); };
        for (size_t pos = 0; pos + N <= m.cap.size(); pos += N / 2, ++frames) {
            std::fill(d.begin(), d.end(), 0.0f);
            for (int i = 0; i < N; ++i) d[i] = m.cap[pos + i] * (0.5f - 0.5f * std::cos(juce::MathConstants<float>::twoPi * i / N));
            fft.performFrequencyOnlyForwardTransform(d.data());
            double all = 0, s6 = 0;
            for (int k = 1; k < N / 2; ++k) { const double e = (double) d[k] * d[k]; P[k] += e; all += e; if (k >= bin(5500) && k <= bin(9500)) s6 += e; }
            if (s6 > 0.2 * all) { ++sibilant; sibs.push_back((float) juce::Decibels::gainToDecibels(std::sqrt(2.0 * s6 / (0.375 * N * N)))); }
            if (frames % 4 == 0) {
                const float* x = m.cap.data() + pos;
                const int lo = (int) (sr / 600), hi = juce::jmin((int) (sr / 70), N / 2);
                std::vector<double> r(hi, 0.0);
                double best = 0;
                for (int lag = lo; lag < hi; ++lag) {
                    double a = 0, b = 1.0e-12, c = 1.0e-12;
                    for (int i = 0; i < N / 2; ++i) { a += x[i] * x[i + lag]; b += x[i] * x[i]; c += x[i + lag] * x[i + lag]; }
                    r[lag] = a / std::sqrt(b * c); best = juce::jmax(best, r[lag]);
                }
                if (best > 0.6)
                    for (int lag = lo + 1; lag < hi - 1; ++lag)
                        if (r[lag] > 0.9 * best && r[lag] >= r[lag + 1] && r[lag] >= r[lag - 1]) { pitches.push_back(sr / lag); break; }
            }
        }
        std::vector<double> S(N / 2);
        for (int k = 1; k < N / 2; ++k) S[k] = 10.0 * std::log10(P[k] / juce::jmax(1, frames));
        double w = 0, sx = 0, sy = 0, xx = 0, xy = 0;
        for (int k = bin(100); k < bin(10000); ++k) {
            const double v = 1.0 / k, x = std::log2((double) k);
            w += v; sx += v * x; sy += v * S[k]; xx += v * x * x; xy += v * x * S[k];
        }
        const double slope = (w * xy - sx * sy) / (w * xx - sx * sx), base = (sy - slope * sx) / w;
        auto excess = [&](double a, double b) {
            double t = 0; int c = 0;
            for (int k = bin(a); k <= bin(b); ++k, ++c) t += S[k] - (base + slope * std::log2((double) k));
            return (float) (t / juce::jmax(1, c));
        };
        boxy = excess(200, 450); harsh = excess(2500, 5000); airLack = -excess(10000, 16000);
        resF = 0; double resDb = 9.0;
        for (int k = bin(150); k < bin(5000); ++k) {
            double t = 0; const int a = (int) (k * 0.8), b = (int) (k * 1.25) + 1;
            for (int j = a; j <= b; ++j) t += S[j];
            const double e = S[k] - t / (b - a + 1);
            if (e > resDb) { resDb = e; resF = (float) (k * sr / N); }
        }
        std::sort(pitches.begin(), pitches.end()); std::sort(sibs.begin(), sibs.end());
        sibThr = sibs.empty() ? -24.0f : juce::jlimit(-48.0f, -12.0f, sibs[sibs.size() / 2]);
        const double crest = juce::Decibels::gainToDecibels(peak / std::sqrt(sq / m.cap.size() + 1.0e-12));
        auto lvl = [](float v) { return juce::String(v > 4 ? "High" : v > 1.5f ? "Medium" : "Low"); };
        message = "Pitch: " + (pitches.empty() ? juce::String("not detected")
                    : juce::String((int) pitches[pitches.size() / 10]) + " - " + juce::String((int) pitches[pitches.size() * 9 / 10]) + " Hz")
                + "\n\nResonance: " + (resF > 0 ? juce::String((int) resF) + " Hz" : juce::String("none strong"))
                + "\n\nBoxiness: " + lvl(boxy) + "\n\nHarshness: " + lvl(harsh)
                + "\n\nSibilance: " + juce::String(100 * sibilant / juce::jmax(1, frames)) + "% of time"
                + "\n\nAir deficit: " + juce::String(juce::jmax(0.0f, airLack), 1) + " dB"
                + "\n\nCrest factor: " + juce::String(crest, 1) + " dB";
    }
    void set(const juce::String& id, float v) { auto* p = s.getParameter(id); p->setValueNotifyingHost(p->convertTo0to1(v)); }
    void write(float k)
    {
        const auto& p = profiles[chosen];
        const float freq[5] = { 200, 450, 1000, 2800, 5000 };
        float gain[5];
        for (int i = 0; i < 5; ++i) gain[i] = p.b[i] * k;
        gain[0] -= juce::jlimit(0.0f, 4.0f, boxy * 0.5f) * k;
        gain[3] -= juce::jlimit(0.0f, 4.0f, harsh * 0.5f) * k;
        int res = -1;
        if (resF > 0) {
            res = 0;
            for (int i = 1; i < 5; ++i) if (std::abs(std::log(resF / freq[i])) < std::abs(std::log(resF / freq[res]))) res = i;
        }
        for (int i = 0; i < 5; ++i) {
            const juce::String n(i);
            set("f" + n, i == res ? resF : freq[i]);
            set("q" + n, i == res ? 4.0f : 1.0f);
            set("b" + n, juce::jlimit(-6.0f, 6.0f, i == res ? juce::jmin(gain[i], -3.0f * k) : gain[i]));
            set("t" + n, -30); set("r" + n, (i == 0 || i == 3) ? 1.0f + (p.ratio - 1.0f) * k : 1.0f); set("m" + n, 0);
        }
        set("cut", p.cut); set("shelf", p.shelf * k + juce::jlimit(0.0f, 3.0f, airLack * 0.25f) * k);
        set("air", p.air * k); set("mid", p.mid * k); set("drive", p.drive * k); set("mode", (float) p.mode);
        set("dsAmt", p.deess * k); set("dsThr", sibThr);
    }
    void applyProfile()
    {
        write(0.5f);  m.slots[0] = s.copyState();
        write(1.35f); m.slots[2] = s.copyState();
        write(1.0f);  m.slots[1] = s.copyState();
        m.slot = 1; m.made = true;
    }
    juce::AudioProcessorValueTreeState& s;
    Shared& m;
    juce::TextButton pick[5], apply, cancel, save, again;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String message;
    bool done = false;
    int chosen = 0;
    float boxy = 0, harsh = 0, airLack = 0, resF = 0, sibThr = -24;
};
