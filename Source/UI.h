#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

struct Shared {
    juce::UndoManager undo;
    std::atomic<float> inPk{0}, outPk{0}, ring[2048]{}, dyn[5]{};
    std::atomic<int> pos{0};
    juce::ValueTree slots[3];
    int slot = 0;
    bool made = false;
    std::vector<float> cap;
    std::atomic<int> capPos{-1};
    double sr = 44100;
};

static const juce::Colour cyan(0xff5ec8ff), panel(0xff202833), raised(0xff293341), ink(0xffe6edf3), dim(0xff9aa9b9);
static const juce::Colour nodeCol[7] = { juce::Colour(0xffa78bfa), juce::Colour(0xffff4d6d), juce::Colour(0xffff9f43),
    juce::Colour(0xff4db8ff), juce::Colour(0xffffe45c), juce::Colour(0xfff062d6), juce::Colour(0xff6de8ff) };

struct Look : juce::LookAndFeel_V4 {
    Look() {
        setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour(juce::Slider::textBoxTextColourId, ink);
        setColour(juce::Slider::trackColourId, cyan.withAlpha(0.35f));
        setColour(juce::Slider::backgroundColourId, raised);
        setColour(juce::TextButton::buttonColourId, raised);
        setColour(juce::TextButton::buttonOnColourId, cyan);
        setColour(juce::TextButton::textColourOnId, juce::Colour(0xff181e26));
    }
    void drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float v, float a0, float a1, juce::Slider&) override {
        auto c = juce::Rectangle<float>((float) x, (float) y, (float) w, (float) h).getCentre();
        float r = juce::jmin(w, h) * 0.5f - 4.0f, a = a0 + v * (a1 - a0);
        for (int i = 0; i <= 10; ++i) {
            float t = a0 + (a1 - a0) * i / 10.0f;
            g.setColour(dim.withAlpha(0.5f));
            g.drawLine({ c.getPointOnCircumference(r, t), c.getPointOnCircumference(r + 3, t) }, 1.0f);
        }
        juce::Path arc; arc.addCentredArc(c.x, c.y, r - 3, r - 3, 0, a0, a, true);
        g.setColour(cyan.withAlpha(0.25f)); g.strokePath(arc, juce::PathStrokeType(7.0f));
        g.setColour(cyan); g.strokePath(arc, juce::PathStrokeType(2.5f));
        float k = r - 8;
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xffdde4ea), c.x - k, c.y - k, juce::Colour(0xff6f7b87), c.x + k, c.y + k, false));
        g.fillEllipse(c.x - k, c.y - k, k * 2, k * 2);
        g.setColour(juce::Colour(0xffb8c2cc)); g.fillEllipse(c.x - k + 4, c.y - k + 4, k * 2 - 8, k * 2 - 8);
        g.setColour(juce::Colour(0xff181e26));
        g.drawLine({ c.getPointOnCircumference(k * 0.35f, a), c.getPointOnCircumference(k - 3, a) }, 2.5f);
    }
};

#include "Analyze.h"

class Editor : public juce::AudioProcessorEditor, private juce::Timer {
    using APVTS = juce::AudioProcessorValueTreeState;
    using C = juce::dsp::IIR::Coefficients<float>;
public:
    Editor(juce::AudioProcessor& p, APVTS& st, Shared& sh) : AudioProcessorEditor(p), s(st), m(sh) {
        setLookAndFeel(&look);
        knob("air", "HIGH AIR", 335, 552); knob("airf", "AIR FOCUS", 455, 552); knob("silk", "DE-HARSH", 575, 552);
        knob("mid", "MID AIR", 335, 636); knob("midf", "PRESENCE", 455, 636); knob("duck", "DYN DUCK", 575, 636);
        knob("drive", "DRIVE", 710, 590); knob("tone", "TONE", 782, 590); knob("harm", "HARMONICS", 854, 590);
        knob("touch", "TOUCH", 926, 590); knob("mix", "MIX", 998, 590);
        knob("dsThr", "DE-ESS THR", 130, 552); knob("dsAmt", "DE-ESS AMT", 215, 552);
        fader("in", 1092); fader("out", 1136);
        const char* modes[4] = { "Tape", "Tube", "Console", "Distort" };
        for (int i = 0; i < 4; ++i)
            modeB[i] = button(modes[i], 718 + i * 87, 550, 82, [this, i] { set("mode", (float) i); });
        const char* names[3] = { "A: Clean", "B: Bright Air", "C: Warm Drive" };
        for (int i = 0; i < 3; ++i) slotB[i] = button(names[i], 24 + i * 94, 664, 90, [this, i] { choose(i); });
        button("UNDO", 700, 22, 60, [this] { m.undo.undo(); });
        button("REDO", 766, 22, 60, [this] { m.undo.redo(); });
        button("ANALYZE VOCAL", 850, 22, 180, [this] { drawer->start(); });
        button("LOAD", 420, 22, 70, [this] { presetDialog(s, chooser, false); });
        button("SAVE PRESET", 498, 22, 110, [this] { presetDialog(s, chooser, true); });
        autoB = button("AUTO GAIN", 1090, 420, 90, [] {}); limB = button("LIMITER", 1090, 672, 90, [] {});
        for (auto* b : { autoB, limB }) b->setClickingTogglesState(true);
        autoA = std::make_unique<APVTS::ButtonAttachment>(s, "auto", *autoB);
        limA = std::make_unique<APVTS::ButtonAttachment>(s, "lim", *limB);
        const char* n[7] = { "FREQ", "GAIN", "Q", "THRESHOLD", "RATIO", "ATTACK ms", "RELEASE ms" };
        for (int i = 0; i < 7; ++i) {
            strip[i].setSliderStyle(juce::Slider::LinearBar); strip[i].setName(n[i]);
            strip[i].setBounds(24 + i * 130, 466, 124, 28); addAndMakeVisible(strip[i]);
        }
        expandB = button("Compress", 940, 466, 120, [] {});
        expandB->setClickingTogglesState(true);
        select(0);
        drawer = std::make_unique<Drawer>(s, m);
        drawer->setBounds(24, 84, 460, 420);
        addChildComponent(*drawer);
        setSize(1200, 720);
        startTimerHz(30);
    }
    ~Editor() override { setLookAndFeel(nullptr); }

    void paint(juce::Graphics& g) override {
        g.fillAll(juce::Colour(0xff181e26));
        g.setColour(panel);
        for (auto r : { juce::Rectangle<int>(12, 78, 1060, 426), { 12, 512, 300, 196 }, { 322, 512, 370, 196 },
                        { 702, 512, 370, 196 }, { 1082, 78, 106, 630 } })
            g.fillRoundedRectangle(r.toFloat(), 10.0f);
        text(g, "METREAL", 20, 14, 150, 32, ink, 28); text(g, "EQ", 160, 14, 60, 32, cyan, 28);
        text(g, "HYBRID VOCAL EQUALIZER - DYNAMIC PROCESSOR", 20, 46, 340, 16, dim, 11);
        text(g, "VOCAL CONTROL", 24, 520, 200, 18, ink, 13); text(g, "MID AIR & HIGH AIR", 334, 520, 250, 18, ink, 13);
        text(g, "CHARACTER SATURATION & DRIVE", 714, 520, 300, 18, ink, 13);
        text(g, "IN       OUT", 1100, 88, 90, 18, dim, 11);
        for (auto& k : knobs) text(g, k->getName(), k->getX() - 5, k->getY() - 12, k->getWidth() + 10, 12, dim, 10);
        for (auto& k : strip) text(g, k.getName(), k.getX(), 450, 124, 14, nodeCol[band + 1], 10);
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 40; ++i) {
                float db = -60.0f + i * 1.5f;
                auto col = db > -3 ? juce::Colours::red : db > -12 ? juce::Colours::yellow : cyan;
                g.setColour(level[ch] >= db ? col : raised);
                g.fillRect(1104 + ch * 44, 405 - i * 7, 18, 5);
            }
        graph(g);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        drag = -1;
        for (int i = 0; i < 7; ++i) if (node(i).getDistanceFrom(e.position) < 14) drag = i;
        if (drag > 0 && drag < 6) select(drag - 1);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        if (drag < 0) return;
        float f = 20.0f * std::pow(1000.0f, juce::jlimit(0.0f, 1.0f, (e.position.x - plot.getX()) / plot.getWidth()));
        float gn = (plot.getCentreY() - e.position.y) / plot.getHeight() * 36.0f;
        if (drag == 0) set("cut", f);
        else if (drag == 6) set("shelf", gn);
        else { set(id('f', drag - 1), f); set(id('b', drag - 1), gn); }
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override {
        for (int i = 1; i < 6; ++i)
            if (node(i).getDistanceFrom(e.position) < 20) set(id('q', i - 1), val(id('q', i - 1)) + w.deltaY * 2.0f);
    }

private:
    static juce::String id(char c, int i) { return juce::String::charToString((juce::juce_wchar) c) + juce::String(i); }
    float val(const juce::String& p) const { return s.getRawParameterValue(p)->load(); }
    void set(const juce::String& p, float v) { auto* q = s.getParameter(p); q->setValueNotifyingHost(q->convertTo0to1(v)); }
    static void text(juce::Graphics& g, const juce::String& t, int x, int y, int w, int h, juce::Colour c, float size) {
        g.setColour(c); g.setFont(juce::Font(juce::FontOptions(size, size > 12 ? juce::Font::bold : juce::Font::plain)));
        g.drawText(t, x, y, w, h, juce::Justification::centredLeft);
    }
    void knob(const char* p, const char* name, int x, int y) {
        auto k = std::make_unique<juce::Slider>(juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow);
        k->setName(name); k->setBounds(x, y, 72, 70); k->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 64, 14);
        addAndMakeVisible(*k); links.add(new APVTS::SliderAttachment(s, p, *k)); knobs.push_back(std::move(k));
    }
    void fader(const char* p, int x) {
        auto k = std::make_unique<juce::Slider>(juce::Slider::LinearVertical, juce::Slider::TextBoxBelow);
        k->setName(p[0] == 'i' ? "IN" : "OUT"); k->setBounds(x, 468, 44, 194); k->setTextBoxStyle(juce::Slider::TextBoxBelow, false, 44, 14);
        addAndMakeVisible(*k); links.add(new APVTS::SliderAttachment(s, p, *k)); knobs.push_back(std::move(k));
    }
    juce::TextButton* button(const juce::String& t, int x, int y, int w, std::function<void()> f) {
        auto* b = buttons.add(new juce::TextButton(t));
        b->setBounds(x, y, w, 28); b->onClick = std::move(f); addAndMakeVisible(b); return b;
    }
    void select(int b) {
        band = b;
        const char c[7] = { 'f', 'b', 'q', 't', 'r', 'a', 'l' };
        for (int i = 0; i < 7; ++i) { stripA[i].reset(); stripA[i] = std::make_unique<APVTS::SliderAttachment>(s, id(c[i], b), strip[i]); }
        expandA.reset(); expandA = std::make_unique<APVTS::ButtonAttachment>(s, id('m', b), *expandB);
    }
    void choose(int n) {
        m.slots[m.slot] = s.copyState();
        if (m.slots[n].isValid()) s.replaceState(m.slots[n].createCopy());
        else if (n == 1) { set("shelf", 3); set("air", 35); set("dsAmt", 4); }
        else if (n == 2) { set("mode", 1); set("drive", 35); set("b1", 2); }
        m.slot = n;
    }
    juce::Point<float> node(int i) const {
        float f = i == 0 ? val("cut") : i == 6 ? 12000.0f : val(id('f', i - 1));
        float gn = i == 0 ? 0.0f : i == 6 ? val("shelf") : val(id('b', i - 1));
        return { fx(f), plot.getCentreY() - gn / 36.0f * plot.getHeight() };
    }
    float fx(float f) const { return plot.getX() + plot.getWidth() * std::log10(f / 20.0f) / 3.0f; }

    void graph(juce::Graphics& g) {
        text(g, "SMOOTH MULTI-BAND PARAMETRIC & DYNAMIC EQ", 24, 86, 420, 18, ink, 13);
        g.setColour(dim.withAlpha(0.12f));
        for (float f : { 50.f, 100.f, 200.f, 500.f, 1000.f, 2000.f, 5000.f, 10000.f }) {
            g.drawVerticalLine((int) fx(f), plot.getY(), plot.getBottom());
            text(g, f < 1000 ? juce::String((int) f) : juce::String((int) f / 1000) + "k", (int) fx(f) - 10, 428, 40, 14, dim, 10);
            g.setColour(dim.withAlpha(0.12f));
        }
        for (int d = -12; d <= 12; d += 6) g.drawHorizontalLine((int) (plot.getCentreY() - d / 36.0f * plot.getHeight()), plot.getX(), plot.getRight());
        double sr = processor.getSampleRate() > 0 ? processor.getSampleRate() : 44100.0;
        juce::Path spec; spec.startNewSubPath(plot.getX(), plot.getBottom());
        for (int i = 0; i <= 200; ++i) {
            float f = 20.0f * std::pow(1000.0f, i / 200.0f), bin = juce::jlimit(1.0f, 1022.0f, (float) (f * 2048 / sr));
            int b = (int) bin; float v = smooth[b] + (bin - b) * (smooth[b + 1] - smooth[b]);
            spec.lineTo(fx(f), juce::jmap(juce::jlimit(-90.0f, 0.0f, v), -90.0f, 0.0f, plot.getBottom(), plot.getY()));
        }
        spec.lineTo(plot.getRight(), plot.getBottom());
        g.setColour(dim.withAlpha(0.18f)); g.fillPath(spec);
        C::Ptr co[7];
        co[0] = C::makeHighPass(sr, val("cut"));
        for (int i = 0; i < 5; ++i)
            co[i + 1] = C::makePeakFilter(sr, val(id('f', i)), val(id('q', i)), juce::Decibels::decibelsToGain(val(id('b', i)) + m.dyn[i].load()));
        co[6] = C::makeHighShelf(sr, juce::jmin(12000.0, sr * 0.4), 0.707f, juce::Decibels::decibelsToGain(val("shelf")));
        juce::Path total;
        float sum[301] = {};
        for (int n = 0; n < 7; ++n) {
            juce::Path one;
            for (int i = 0; i <= 300; ++i) {
                float f = 20.0f * std::pow(1000.0f, i / 300.0f);
                float db = (float) juce::Decibels::gainToDecibels(co[n]->getMagnitudeForFrequency(f, sr));
                sum[i] += db;
                float y = juce::jlimit(plot.getY(), plot.getBottom(), plot.getCentreY() - db / 36.0f * plot.getHeight());
                if (i == 0) one.startNewSubPath(fx(f), y); else one.lineTo(fx(f), y);
            }
            g.setColour(nodeCol[n]); g.strokePath(one, juce::PathStrokeType(1.5f));
            one.lineTo(plot.getRight(), plot.getCentreY()); one.lineTo(plot.getX(), plot.getCentreY());
            g.setColour(nodeCol[n].withAlpha(0.12f)); g.fillPath(one);
        }
        for (int i = 0; i <= 300; ++i) {
            float x = plot.getX() + plot.getWidth() * i / 300.0f;
            float y = juce::jlimit(plot.getY(), plot.getBottom(), plot.getCentreY() - sum[i] / 36.0f * plot.getHeight());
            if (i == 0) total.startNewSubPath(x, y); else total.lineTo(x, y);
        }
        g.setColour(ink.withAlpha(0.8f)); g.strokePath(total, juce::PathStrokeType(2.0f));
        const char* names[7] = { "Low Cut", "Mud/Boxy", "Low Mid", "Body", "Upper Mid", "Clarity", "Air/Gloss" };
        for (int n = 0; n < 7; ++n) {
            auto p = node(n);
            g.setColour(nodeCol[n].withAlpha(0.3f)); g.fillEllipse(p.x - 14, p.y - 14, 28, 28);
            g.setColour(nodeCol[n]); g.fillEllipse(p.x - 8, p.y - 8, 16, 16);
            text(g, names[n], (int) p.x - 24, (int) p.y - 32, 80, 14, nodeCol[n], 11);
        }
    }

    void timerCallback() override {
        float d[4096] = {};
        int p = m.pos.load();
        for (int i = 0; i < 2048; ++i) d[i] = m.ring[(p + i) & 2047].load();
        window.multiplyWithWindowingTable(d, 2048);
        fft.performFrequencyOnlyForwardTransform(d);
        for (int i = 0; i < 1024; ++i) {
            float v = juce::Decibels::gainToDecibels(d[i] / 512.0f, -100.0f);
            smooth[i] += (v > smooth[i] ? 0.6f : 0.15f) * (v - smooth[i]);
        }
        float pk[2] = { m.inPk.exchange(0), m.outPk.exchange(0) };
        for (int i = 0; i < 2; ++i) level[i] = juce::jmax(level[i] - 1.5f, juce::Decibels::gainToDecibels(pk[i], -100.0f));
        for (int i = 0; i < 4; ++i) modeB[i]->setToggleState((int) val("mode") == i, juce::dontSendNotification);
        for (int i = 0; i < 3; ++i) slotB[i]->setToggleState(m.slot == i, juce::dontSendNotification);
        if (m.made) { slotB[0]->setButtonText("A: Subtle"); slotB[1]->setButtonText("B: Profile"); slotB[2]->setButtonText("C: Strong"); }
        expandB->setButtonText(expandB->getToggleState() ? "Expand" : "Compress");
        if (! juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) m.undo.beginNewTransaction();
        repaint();
    }

    APVTS& s; Shared& m; Look look;
    std::unique_ptr<Drawer> drawer;
    std::unique_ptr<juce::FileChooser> chooser;
    const juce::Rectangle<float> plot { 34, 112, 1020, 312 };
    std::vector<std::unique_ptr<juce::Slider>> knobs;
    juce::Slider strip[7];
    juce::OwnedArray<juce::TextButton> buttons;
    juce::OwnedArray<APVTS::SliderAttachment> links;
    std::unique_ptr<APVTS::SliderAttachment> stripA[7];
    std::unique_ptr<APVTS::ButtonAttachment> expandA, autoA, limA;
    juce::TextButton *modeB[4], *slotB[3], *autoB, *limB, *expandB;
    juce::dsp::FFT fft { 11 };
    juce::dsp::WindowingFunction<float> window { 2048, juce::dsp::WindowingFunction<float>::hann };
    float smooth[1024] = {}, level[2] = { -100, -100 };
    int band = 0, drag = -1;
};
