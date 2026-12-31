#include <juce_audio_utils/juce_audio_utils.h>
#include "Detector.h"

static juce::String keyName (int k, bool flats)
{
    static const char* s[] = { "C","C#","D","D#","E","F","F#","G","G#","A","A#","B" };
    static const char* f[] = { "C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B" };
    return flats ? f[k % 12] : s[k % 12];
}
static juce::String modeName (int k) { return k < 12 ? "Major" : "Minor"; }

class Processor : public juce::AudioProcessor
{
public:
    Processor() : AudioProcessor (BusesProperties()
        .withInput ("Input", juce::AudioChannelSet::stereo(), true)
        .withOutput ("Output", juce::AudioChannelSet::stereo(), true)) {}

    KeyDetector detector;
    std::atomic<int> manual { -1 };     // -1 = automatico
    std::atomic<bool> flats { true };

    void prepareToPlay (double sr, int) override { detector.prepare (sr); }
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        const auto in = l.getMainInputChannelSet();
        return in == l.getMainOutputChannelSet()
            && (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
    }
    // El audio pasa sin cambios; solo se analiza.
    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer&) override
    {
        const int ch = getTotalNumInputChannels();
        if (ch == 0) return;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            float x = 0;
            for (int c = 0; c < ch; ++c) x += b.getSample (c, i);
            detector.push (x / (float) ch);
        }
    }
    int shownKey() const { return manual >= 0 ? manual.load() : detector.ranked[0].load(); }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "JDS keyDetector"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& d) override
    {
        juce::XmlElement x ("JDSKEY");
        x.setAttribute ("key", shownKey());   // la tonalidad queda fijada en el proyecto
        x.setAttribute ("flats", flats.load());
        copyXmlToBinary (x, d);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto x = getXmlFromBinary (data, size))
        {
            manual = juce::jlimit (-1, 23, x->getIntAttribute ("key", -1));
            flats = x->getBoolAttribute ("flats", true);
        }
    }
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
    const juce::Colour yellow { 0xffffd21f }, dark { 0xff1c1a14 }, cream { 0xfffff6cc };
public:
    explicit Editor (Processor& pr) : AudioProcessorEditor (pr), p (pr)
    {
        for (auto* b : { &undo, &redo, &reset, &edit, &alts, &notation, &send })
        {
            b->setColour (juce::TextButton::buttonColourId, dark);
            b->setColour (juce::TextButton::textColourOffId, cream);
            addAndMakeVisible (b);
        }
        undo.onClick = [this] { if (at > 0) p.manual = history[(size_t) --at]; };
        redo.onClick = [this] { if (at + 1 < (int) history.size()) p.manual = history[(size_t) ++at]; };
        reset.onClick = [this] { choose (-1); p.detector.resetRequest = true; };
        notation.onClick = [this] { p.flats = ! p.flats.load(); };
        send.onClick = [this]
        {
            const int k = p.shownKey();
            if (k < 0) return;
            juce::SystemClipboard::copyTextToClipboard (keyName (k, p.flats) + " " + modeName (k));
            copied = 45;
        };
        edit.onClick = [this]
        {
            juce::PopupMenu m;
            m.addItem (100, "Auto", true, p.manual < 0);
            for (int k = 0; k < 24; ++k)
                m.addItem (k + 1, keyName (k, p.flats) + " " + modeName (k), true, p.manual == k);
            show (m, edit);
        };
        alts.onClick = [this]
        {
            juce::PopupMenu m;
            for (int i = 0; i < 4; ++i)
            {
                const int k = p.detector.ranked[(size_t) i];
                if (k >= 0 && k != p.shownKey())
                    m.addItem (k + 1, keyName (k, p.flats) + " " + modeName (k));
            }
            if (m.getNumItems() == 0) m.addItem (200, "Reproduce audio primero", false);
            show (m, alts);
        };
        history = { p.manual.load() };
        setSize (480, 320);
        startTimerHz (30);
    }

    void resized() override
    {
        undo.setBounds (12, 10, 36, 26);
        redo.setBounds (52, 10, 36, 26);
        reset.setBounds (398, 10, 70, 26);
        edit.setBounds (404, 62, 40, 26);
        alts.setBounds (150, 204, 180, 28);
        notation.setBounds (34, 268, 70, 32);
        send.setBounds (160, 266, 160, 36);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (yellow);
        g.setColour (dark);
        g.setFont (juce::FontOptions (22.0f, juce::Font::bold));
        g.drawText ("JDS keyDetector", 0, 8, getWidth(), 30, juce::Justification::centred);

        juce::Rectangle<float> screen (24, 50, 432, 194);
        g.fillRoundedRectangle (screen, 24.0f);

        for (int i = 0; i < 12; ++i)   // energia por nota
        {
            const float h = 80.0f * p.detector.chromaOut[(size_t) i];
            g.setColour (yellow.withAlpha (0.22f));
            g.fillRect (48.0f + i * 33.0f, 198.0f - h, 22.0f, h);
        }

        const int k = p.shownKey();
        g.setColour (cream);
        if (k < 0)
        {
            g.setFont (juce::FontOptions (26.0f));
            g.drawText (juce::String::fromUTF8 ("Escuchando\xE2\x80\xA6"), screen.translated (0, -16), juce::Justification::centred);
        }
        else
        {
            g.setFont (juce::FontOptions (96.0f, juce::Font::bold));
            g.drawText (keyName (k, p.flats), 40, 80, 230, 110, juce::Justification::centredRight);
            g.setFont (juce::FontOptions (38.0f));
            g.drawText (modeName (k), 282, 112, 150, 60, juce::Justification::centredLeft);
        }
        g.setFont (juce::FontOptions (12.0f));
        g.drawText (p.manual >= 0 ? "FIJADA" : "AUTO", 44, 64, 70, 18, juce::Justification::centredLeft);

        g.setColour (dark);
        g.setFont (juce::FontOptions (15.0f, juce::Font::bold));
        g.drawText ("A = " + juce::String (p.detector.refHz.load(), 1) + " Hz", 340, 268, 126, 32, juce::Justification::centred);
    }

private:
    void choose (int k)
    {
        history.resize ((size_t) at + 1);
        history.push_back (k);
        ++at;
        p.manual = k;
    }
    void show (juce::PopupMenu& m, juce::Component& target)
    {
        juce::Component::SafePointer<Editor> safe (this);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target).withParentComponent (this),
                         [safe] (int r)
                         {
                             if (safe != nullptr && r > 0 && r != 200)
                                 safe->choose (r == 100 ? -1 : r - 1);
                         });
    }
    void timerCallback() override
    {
        notation.setButtonText (p.flats ? "[b]  #" : "b  [#]");
        send.setButtonText (copied > 0 ? "COPIADA" : "COPIAR KEY");
        if (copied > 0) --copied;
        repaint();
    }

    Processor& p;
    juce::TextButton undo { "<" }, redo { ">" }, reset { "RESET" }, edit { "EDIT" },
                     alts { "+ Escalas alternativas" }, notation, send;
    std::vector<int> history;
    int at = 0, copied = 0;
};

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Processor(); }
