#include <juce_audio_utils/juce_audio_utils.h>
#include <deque>
#include "Dsp.h"
using namespace juce;
static const char* kNotes[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};

class TrueNote : public AudioProcessor {
public:
    Engine engine;
    AudioProcessorValueTreeState state{*this, nullptr, "P", layout()};
    TrueNote() : AudioProcessor(BusesProperties().withInput("In", AudioChannelSet::stereo())
                                                 .withOutput("Out", AudioChannelSet::stereo())) {}
    static AudioProcessorValueTreeState::ParameterLayout layout() {
        StringArray keys(kNotes, 12), scales;
        for (auto& s : kScales) scales.add(s.name);
        auto knob = [](const char* id, const char* name, float def) {
            return std::make_unique<AudioParameterFloat>(ParameterID{id, 1}, name, NormalisableRange<float>(0, 100, 1), def); };
        return { knob("speed", "Speed", 60), knob("flex", "Flex Tune", 70), knob("freedom", "Freedom", 40),
            std::make_unique<AudioParameterChoice>(ParameterID{"key",1}, "Key", keys, 0),
            std::make_unique<AudioParameterChoice>(ParameterID{"scale",1}, "Scale", scales, 0),
            std::make_unique<AudioParameterInt>(ParameterID{"mask",1}, "Custom Notes", 0, 4095, 4095),
            std::make_unique<AudioParameterBool>(ParameterID{"auto",1}, "Auto Key", false) };
    }
    float val(const char* id) const { return state.getRawParameterValue(id)->load(); }
    void set(const char* id, float v) {
        auto* p = state.getParameter(id);
        p->beginChangeGesture(); p->setValueNotifyingHost(p->convertTo0to1(v)); p->endChangeGesture();
    }
    void prepareToPlay(double sr, int) override { engine.prepare(sr); setLatencySamples(engine.latency()); }
    void releaseResources() override {}
    void processBlock(AudioBuffer<float>& b, MidiBuffer&) override {
        ScopedNoDenormals nd;
        Params p{val("speed"), val("flex"), val("freedom"), (int)val("key"), (int)val("scale"), (int)val("mask"), val("auto") > 0.5f};
        int ins = getTotalNumInputChannels();
        for (int i = 0; i < b.getNumSamples(); ++i) {
            float x = 0; // pick the louder channel so a mic on one input keeps full level
            for (int c = 0; c < ins; ++c) if (std::abs(b.getSample(c, i)) > std::abs(x)) x = b.getSample(c, i);
            float y = engine.process(x, p);
            for (int c = 0; c < b.getNumChannels(); ++c) b.setSample(c, i, y);
        }
    }
    AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const String getName() const override { return "TrueNote"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.05; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const String getProgramName(int) override { return {}; }
    void changeProgramName(int, const String&) override {}
    void getStateInformation(MemoryBlock& d) override { if (auto x = state.copyState().createXml()) copyXmlToBinary(*x, d); }
    void setStateInformation(const void* d, int n) override {
        if (auto x = getXmlFromBinary(d, n)) state.replaceState(ValueTree::fromXml(*x)); }
};

class Editor : public AudioProcessorEditor, private Timer {
    TrueNote& proc;
    Slider knobs[3]; Label labels[3];
    ComboBox key, scale; ToggleButton autoKey{"Auto Key (realtime)"};
    TextButton notes[12], presets[3], reset{"Reset Key"};
    std::unique_ptr<AudioProcessorValueTreeState::SliderAttachment> ka[3];
    std::unique_ptr<AudioProcessorValueTreeState::ComboBoxAttachment> keyA, scaleA;
    std::unique_ptr<AudioProcessorValueTreeState::ButtonAttachment> autoA;
    std::deque<std::pair<float, float>> history;
public:
    Editor(TrueNote& p) : AudioProcessorEditor(p), proc(p) {
        const char* ids[] = {"speed", "flex", "freedom"};
        const char* names[] = {"SPEED", "FLEX TUNE", "FREEDOM"};
        for (int i = 0; i < 3; ++i) {
            knobs[i].setSliderStyle(Slider::RotaryHorizontalVerticalDrag);
            knobs[i].setTextBoxStyle(Slider::TextBoxBelow, false, 60, 20);
            labels[i].setText(names[i], dontSendNotification); labels[i].setJustificationType(Justification::centred);
            addAndMakeVisible(knobs[i]); addAndMakeVisible(labels[i]);
            ka[i] = std::make_unique<AudioProcessorValueTreeState::SliderAttachment>(p.state, ids[i], knobs[i]);
        }
        for (int i = 0; i < 12; ++i) key.addItem(kNotes[i], i + 1);
        for (int i = 0; i < kNumScales; ++i) scale.addItem(kScales[i].name, i + 1);
        for (Component* c : {(Component*)&key, (Component*)&scale, (Component*)&autoKey, (Component*)&reset}) addAndMakeVisible(c);
        keyA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.state, "key", key);
        scaleA = std::make_unique<AudioProcessorValueTreeState::ComboBoxAttachment>(p.state, "scale", scale);
        autoA = std::make_unique<AudioProcessorValueTreeState::ButtonAttachment>(p.state, "auto", autoKey);
        reset.onClick = [this] { proc.engine.resetKey = true; };
        for (int i = 0; i < 12; ++i) {
            notes[i].setButtonText(kNotes[i]);
            notes[i].setColour(TextButton::buttonOnColourId, Colour(0xff0f9d8a));
            notes[i].onClick = [this, i] {
                int m = proc.engine.activeMask;
                if ((int)proc.val("scale") == kCustom && proc.val("auto") < 0.5f) m = (int)proc.val("mask");
                proc.set("auto", 0); proc.set("mask", float(m ^ (1 << i))); proc.set("scale", (float)kCustom); };
            addAndMakeVisible(notes[i]);
        }
        const char* pn[] = {"Soft", "Natural", "Hard"};
        static const float pv[3][3] = {{25, 40, 90}, {60, 70, 50}, {100, 100, 0}};
        for (int i = 0; i < 3; ++i) {
            presets[i].setButtonText(pn[i]);
            presets[i].onClick = [this, i] { proc.set("speed", pv[i][0]); proc.set("flex", pv[i][1]); proc.set("freedom", pv[i][2]); };
            addAndMakeVisible(presets[i]);
        }
        setSize(720, 560); startTimerHz(30);
    }
    void resized() override {
        key.setBounds(20, 16, 80, 28); scale.setBounds(108, 16, 200, 28);
        autoKey.setBounds(320, 16, 170, 28); reset.setBounds(496, 16, 90, 28);
        for (int i = 0; i < 12; ++i) notes[i].setBounds(20 + i * 57, 330, 53, 30);
        for (int i = 0; i < 3; ++i) {
            presets[i].setBounds(20 + i * 100, 372, 92, 28);
            labels[i].setBounds(60 + i * 220, 408, 160, 20); knobs[i].setBounds(80 + i * 220, 430, 120, 118);
        }
    }
    void timerCallback() override {
        history.push_back({proc.engine.inNote, proc.engine.outNote});
        if (history.size() > 180) history.pop_front();
        for (int i = 0; i < 12; ++i)
            notes[i].setToggleState((proc.engine.activeMask >> i) & 1, dontSendNotification);
        bool a = proc.val("auto") > 0.5f; key.setEnabled(!a); scale.setEnabled(!a);
        repaint();
    }
    void paint(Graphics& g) override {
        g.fillAll(Colour(0xff15181e));
        Rectangle<int> box(20, 56, 190, 262), graph(220, 56, 480, 262);
        g.setColour(Colour(0xff0b0d11)); g.fillRect(box); g.fillRect(graph);
        float in = proc.engine.inNote; int t = proc.engine.target;
        g.setColour(Colours::white); g.setFont(72.0f);
        g.drawText(t < 0 ? String("--") : String(kNotes[t % 12]) + String(t / 12 - 1), box.withHeight(120), Justification::centred);
        g.setFont(15.0f);
        String sung = "Input: --", cents;
        if (in >= 0) {
            int n = roundToInt(in);
            sung = "Input: " + String(kNotes[n % 12]) + String(n / 12 - 1);
            cents = String(roundToInt((in - n) * 100)) + " cents";
        }
        g.drawText(sung, 20, 180, 190, 22, Justification::centred);
        g.drawText(cents, 20, 204, 190, 22, Justification::centred);
        if (proc.val("auto") > 0.5f) {
            int type = proc.engine.detType;
            g.setColour(Colour(0xfff5b942)); g.setFont(20.0f);
            g.drawText(type == 2 ? String("Chromatic") : String(kNotes[proc.engine.detKey]) + (type ? " Minor" : " Major"),
                       20, 260, 190, 30, Justification::centred);
        }
        // Pitch history: grey = sung, green = tuned
        float centre = t < 0 ? 60.f : (float)t;
        auto yOf = [&](float n) { return graph.getCentreY() - (n - centre) * graph.getHeight() / 8.f; };
        g.saveState(); g.reduceClipRegion(graph); g.setFont(11.0f);
        for (int n = (int)centre - 4; n <= (int)centre + 4; ++n) {
            bool on = (proc.engine.activeMask >> (((n % 12) + 12) % 12)) & 1;
            g.setColour(Colours::white.withAlpha(on ? 0.3f : 0.07f));
            g.drawHorizontalLine((int)yOf((float)n), (float)graph.getX(), (float)graph.getRight());
            g.drawText(kNotes[((n % 12) + 12) % 12], graph.getX() + 4, (int)yOf((float)n) - 12, 30, 12, Justification::left);
        }
        for (int line = 0; line < 2; ++line) {
            Path path; bool pen = false;
            for (size_t i = 0; i < history.size(); ++i) {
                float v = line ? history[i].second : history[i].first;
                if (v < 0) { pen = false; continue; }
                float x = graph.getX() + i * graph.getWidth() / 180.f;
                if (pen) path.lineTo(x, yOf(v)); else path.startNewSubPath(x, yOf(v));
                pen = true;
            }
            g.setColour(line ? Colour(0xff2ee6c5) : Colours::grey);
            g.strokePath(path, PathStrokeType(line ? 2.5f : 1.5f));
        }
        g.restoreState();
    }
};
AudioProcessorEditor* TrueNote::createEditor() { return new Editor(*this); }
AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new TrueNote(); }
