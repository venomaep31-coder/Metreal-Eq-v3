#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;
using Coef = juce::dsp::IIR::ArrayCoefficients<float>;
using Filter = juce::dsp::IIR::Filter<float>;
using Stereo = juce::dsp::ProcessorDuplicator<Filter, juce::dsp::IIR::Coefficients<float>>;

static const float bandFreq[5] = { 200, 450, 1000, 2800, 5000 };
static const char* bandName[5] = { "Mud 200", "LowMid 450", "Body 1k", "UpMid 2.8k", "Bite 5k" };

#include "UI.h"

static APVTS::ParameterLayout layout()
{
    APVTS::ParameterLayout l;
    auto add = [&l](juce::String id, juce::String name, float lo, float hi, float def) {
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ id, 1 }, name,
              juce::NormalisableRange<float>(lo, hi, 0.1f), def));
    };
    add("in", "Input", -24, 24, 0);
    add("cut", "Low Cut", 20, 300, 80);
    for (int i = 0; i < 5; ++i) add("b" + juce::String(i), bandName[i], -12, 12, 0);
    add("shelf", "Air Shelf 12k", -12, 12, 0);
    add("dsThr", "DeEss Thresh", -60, 0, -24);
    add("dsAmt", "DeEss Amount", 0, 12, 0);
    add("air", "Exciter", 0, 100, 0);
    add("drive", "Drive", 0, 100, 0);
    add("mix", "Drive Mix", 0, 100, 100);
    add("out", "Output", -24, 24, 0);
    l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{ "mode", 1 }, "Mode",
          juce::StringArray{ "Tape", "Tube", "Console", "Grit" }, 0));
    for (int i = 0; i < 5; ++i) {
        auto n = juce::String(i);
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{ "f" + n, 1 }, "Freq " + n,
              juce::NormalisableRange<float>(20, 20000, 1, 0.25f), bandFreq[i]));
        add("q" + n, "Q " + n, 0.1f, 10, 1);
        add("t" + n, "Thresh " + n, -60, 0, -24);
        add("r" + n, "Ratio " + n, 1, 8, 1);
        add("a" + n, "Attack " + n, 0.1f, 100, 10);
        add("l" + n, "Release " + n, 10, 500, 120);
        l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "m" + n, 1 }, "Expand " + n, false));
    }
    add("airf", "Air Focus", 10000, 18000, 12000); add("silk", "De-Harsh", 0, 100, 40);
    add("duck", "Dyn Duck", 0, 100, 50); add("mid", "Mid Air", 0, 100, 0); add("midf", "Presence", 2500, 8000, 4000);
    add("tone", "Tone", -100, 100, 0); add("harm", "Harmonics", 0, 100, 0); add("touch", "Touch", 0, 100, 0);
    l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "auto", 1 }, "Auto Gain", false));
    l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ "lim", 1 }, "Limiter", true));
    return l;
}

static float shape(int mode, float x)
{
    if (mode == 1) return (std::tanh(x + 0.3f) - std::tanh(0.3f)) / 0.915f;
    if (mode == 2) return x / (1.0f + std::abs(x));
    if (mode == 3) return juce::jlimit(-0.6f, 0.8f, x * 1.2f);
    return std::tanh(x);
}

class Metreal : public juce::AudioProcessor
{
public:
    Metreal() : AudioProcessor(BusesProperties()
                    .withInput("Input", juce::AudioChannelSet::stereo(), true)
                    .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
                state(*this, &shared.undo, "state", layout()) {}

    bool isBusesLayoutSupported(const BusesLayout& b) const override
    {
        auto o = b.getMainOutputChannelSet();
        return o == b.getMainInputChannelSet()
            && (o == juce::AudioChannelSet::mono() || o == juce::AudioChannelSet::stereo());
    }

    void prepareToPlay(double rate, int block) override
    {
        sr = rate;
        maxBlock = juce::jlimit(1, 32, block);
        auto ch = (juce::uint32) getTotalNumOutputChannels();
        juce::dsp::ProcessSpec spec{ sr, (juce::uint32) maxBlock, ch };
        updateEq();
        *dc.state = Coef::makeHighPass(sr, 10.0f);
        *tone.state = Coef::makeHighShelf(sr, 3000.0f, 0.707f, 1.0f);
        for (auto* f : { &cut, &shelf, &dc, &tone }) f->prepare(spec);
        for (auto& f : bands) f.prepare(spec);
        for (int c = 0; c < 2; ++c)
        {
            *sib[c].coefficients = Coef::makeBandPass(sr, juce::jmin(7000.0, sr * 0.4), 1.5f);
            *exLow[c].coefficients = Coef::makeHighPass(sr * 4, 6000.0f);
            *exHigh[c].coefficients = Coef::makeHighPass(sr * 4, 10000.0f);
            sib[c].reset(); exLow[c].reset(); exHigh[c].reset();
        }
        os = std::make_unique<juce::dsp::Oversampling<float>>(ch, 2,
             juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
        os->initProcessing((size_t) maxBlock);
        setLatencySamples((int) os->getLatencyInSamples());
        env = 0;
        shared.capPos = -1;
        shared.sr = sr;
        shared.cap.assign((size_t) (sr * 10.0), 0.0f);
        for (int i = 0; i < 5; ++i) { det[i].reset(); denv[i] = 0; }
        for (auto& f : midF) f.reset();
    }
    void releaseResources() override {}

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        juce::dsp::AudioBlock<float> all(buffer);
        for (int pos = 0; pos < buffer.getNumSamples(); pos += maxBlock)
        {
            auto block = all.getSubBlock((size_t) pos, (size_t) juce::jmin(maxBlock, buffer.getNumSamples() - pos));
            process(block);
        }
    }

    juce::AudioProcessorEditor* createEditor() override { return new Editor(*this, state, shared); }
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "METREAL EQ"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock& d) override
    {
        if (auto xml = state.copyState().createXml()) copyXmlToBinary(*xml, d);
    }
    void setStateInformation(const void* d, int n) override
    {
        if (auto xml = getXmlFromBinary(d, n)) state.replaceState(juce::ValueTree::fromXml(*xml));
    }

private:
    float val(juce::StringRef id) const { return state.getRawParameterValue(id)->load(); }
    static float db(float v) { return juce::Decibels::decibelsToGain(v); }

    struct bid {
        char c[3];
        bid(char a, int i) : c{ a, (char) ('0' + i), 0 } {}
        operator juce::StringRef() const { return c; }
    };

    void updateEq()
    {
        *cut.state = Coef::makeHighPass(sr, val("cut"));
        for (int i = 0; i < 5; ++i) {
            const float f = juce::jmin(val(bid('f', i)), (float) sr * 0.45f), q = val(bid('q', i));
            *det[i].coefficients = Coef::makeBandPass(sr, f, q);
            *bands[i].state = Coef::makePeakFilter(sr, f, q, db(val(bid('b', i)) + shared.dyn[i].load()));
        }
        *shelf.state = Coef::makeHighShelf(sr, juce::jmin(12000.0, sr * 0.4), 0.707f, db(val("shelf")));
    }

    void process(juce::dsp::AudioBlock<float>& block)
    {
        const int ch = (int) block.getNumChannels(), n = (int) block.getNumSamples();
        juce::dsp::ProcessContextReplacing<float> ctx(block);
        int start = shared.capPos.load();
        if (start >= 0) {   // capture the dry input, skipping silence
            for (int i = 0; i < n; ++i) gate = juce::jmax(std::abs(block.getSample(0, i)), gate * 0.999f);
            if (gate > 0.006f) {
                int p = start;
                for (int i = 0; i < n && p < (int) shared.cap.size(); ++i) shared.cap[(size_t) p++] = block.getSample(0, i);
                shared.capPos.compare_exchange_strong(start, p);
            }
        }
        block.multiplyBy(db(val("in")));
        float inPeak = 0, inE = 0;
        for (int i = 0; i < n; ++i) {
            const float x = block.getSample(0, i);
            inPeak = juce::jmax(inPeak, std::abs(x));
            inE += x * x;
            for (int b = 0; b < 5; ++b) {
                const float d = std::abs(det[b].processSample(x));
                const float ms = val(bid(d > denv[b] ? 'a' : 'l', b));
                denv[b] = d + std::exp(-1.0f / (float) (ms * 0.001 * sr)) * (denv[b] - d);
            }
        }
        for (int b = 0; b < 5; ++b) {
            const float over = juce::jmax(0.0f, juce::Decibels::gainToDecibels(denv[b]) - val(bid('t', b)));
            const float d = juce::jmin(12.0f, over * (1.0f - 1.0f / val(bid('r', b))));
            shared.dyn[b] = val(bid('m', b)) > 0.5f ? d : -d;
        }
        shared.inPk = juce::jmax(shared.inPk.load(), inPeak);
        updateEq();
        cut.process(ctx);
        for (auto& f : bands) f.process(ctx);
        shelf.process(ctx);

        // De-esser: dynamic cut around 7 kHz, stereo linked
        const float thr = val("dsThr"), amt = val("dsAmt");
        const float att = std::exp(-1.0f / (float) (0.001 * sr)), rel = std::exp(-1.0f / (float) (0.08 * sr));
        for (int i = 0; i < n; ++i)
        {
            float band[2] = { 0, 0 }, peak = 0;
            for (int c = 0; c < ch; ++c)
            {
                band[c] = sib[c].processSample(block.getSample(c, i));
                peak = juce::jmax(peak, std::abs(band[c]));
            }
            env = peak + (peak > env ? att : rel) * (env - peak);
            const float over = juce::jlimit(0.0f, amt, juce::Decibels::gainToDecibels(env) - thr);
            const float g = db(-over);
            for (int c = 0; c < ch; ++c) block.addSample(c, i, band[c] * (g - 1.0f));
        }

        // Drive and exciter at 4x oversampling
        for (auto& f : midF) *f.coefficients = Coef::makeBandPass(sr * 4, val("midf"), 1.0f);
        for (auto& f : exHigh) *f.coefficients = Coef::makeHighPass(sr * 4, juce::jmin(val("airf"), (float) sr * 0.45f));
        const float sib01 = juce::jlimit(0.0f, 1.0f, (juce::Decibels::gainToDecibels(env) - thr) / 12.0f);
        const float duck = db(-9.0f * sib01 * val("duck") / 100.0f);
        const float silk = 1.0f - std::exp(-juce::MathConstants<float>::twoPi * (20000.0f - 80.0f * val("silk")) / (float) (sr * 4));
        const float mid = val("mid") / 100.0f, bias = val("harm") * 0.004f;
        lvl += 0.02f * (inPeak - lvl);
        auto up = os->processSamplesUp(block);
        const int mode = (int) val("mode");
        const float drive = val("drive") / 100.0f, air = val("air") / 100.0f;
        const float gain = (1.0f + drive * 7.0f) * juce::jlimit(0.5f, 2.0f, 1.0f + val("touch") / 100.0f * 2.0f * (lvl - 0.25f));
        const float comp = 0.25f / shape(mode, gain * 0.25f);   // level match at -12 dBFS
        const float mix = val("mix") / 100.0f * juce::jmin(1.0f, drive * 10.0f);
        for (int c = 0; c < ch; ++c)
        {
            auto* d = up.getChannelPointer((size_t) c);
            for (size_t i = 0; i < up.getNumSamples(); ++i)
            {
                const float x = d[i];
                const float y = x + mix * ((shape(mode, gain * x + bias) - shape(mode, bias)) * comp - x);
                const float h = exHigh[c].processSample(std::tanh(3.0f * exLow[c].processSample(y)));
                silkZ[c] += silk * (h - silkZ[c]);
                d[i] = y + air * 0.5f * duck * silkZ[c] + mid * 0.3f * std::tanh(3.0f * midF[c].processSample(y));
            }
        }
        os->processSamplesDown(block);
        dc.process(ctx);
        *tone.state = Coef::makeHighShelf(sr, 3000.0f, 0.707f, db(val("tone") * 0.06f));
        tone.process(ctx);

        float outE = 0;
        for (int i = 0; i < n; ++i) outE += block.getSample(0, i) * block.getSample(0, i);
        inSq += 0.002f * (inE / n - inSq);
        outSq += 0.002f * (outE / n - outSq);
        const float match = val("auto") > 0.5f && inSq > 1.0e-6f && outSq > 1.0e-6f
                          ? juce::jlimit(0.25f, 4.0f, std::sqrt(inSq / outSq)) : 1.0f;
        block.multiplyBy(match);

        // Output trim and soft safety clip (ceiling -1 dBFS)
        const float out = db(val("out")), ceil = db(-1.0f), knee = ceil * 0.8f;
        for (int c = 0; c < ch; ++c)
        {
            auto* d = block.getChannelPointer((size_t) c);
            for (int i = 0; i < n; ++i)
            {
                float x = d[i] * out;
                const float a = std::abs(x);
                if (val("lim") > 0.5f && a > knee) x = std::copysign(knee + (ceil - knee) * std::tanh((a - knee) / (ceil - knee)), x);
                d[i] = x;
            }
        }
        float outPeak = 0;
        for (int i = 0; i < n; ++i) {
            const float x = block.getSample(0, i);
            outPeak = juce::jmax(outPeak, std::abs(x));
            const int p = shared.pos.load();
            shared.ring[p] = x;
            shared.pos = (p + 1) & 2047;
        }
        shared.outPk = juce::jmax(shared.outPk.load(), outPeak);
    }

    Shared shared;
    APVTS state;
    double sr = 44100;
    int maxBlock = 512;
    float env = 0;
    Stereo cut, shelf, dc, tone, bands[5];
    Filter det[5], midF[2];
    float denv[5] = {}, inSq = 0, outSq = 0, lvl = 0.25f, gate = 0, silkZ[2] = {};
    Filter sib[2], exLow[2], exHigh[2];
    std::unique_ptr<juce::dsp::Oversampling<float>> os;
};

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Metreal(); }
