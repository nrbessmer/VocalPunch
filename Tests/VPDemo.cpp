/*
  VPDemo: renders the VocalPunch demo video with the plugin itself. Every segment restarts the vocal phrase and
  plays it through one preset (or bypassed for BEFORE), snapshots the real editor 30 times a second and draws a
  caption band. A drum bed is mixed in under the processed vocal (the bed itself is not processed).
    VPDemo <outDir> <sung.wav> <rap.wav> <drums.wav>   ->  outDir/demo_v.mp4 (no sound) + outDir/demo.wav
*/
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <cstdio>

struct FakeHead : juce::AudioPlayHead
{
    double bpm = 122, sec = 0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo p; p.setIsPlaying (true); p.setBpm (bpm); p.setTimeInSeconds (sec); p.setPpqPosition (sec * bpm / 60.0);
        p.setTimeSignature (TimeSignature { 4, 4 });
        return p;
    }
};
static juce::Component* findByText (juce::Component& root, const juce::String& text)
{
    for (auto* c : root.getChildren())
    {
        if (auto* b = dynamic_cast<juce::Button*> (c)) if (b->getButtonText() == text) return b;
        if (auto* f = findByText (*c, text)) return f;
    }
    return nullptr;
}
static juce::AudioBuffer<float> load (const juce::File& f, double& sr)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (f));
    juce::AudioBuffer<float> b; if (! r) { printf ("cannot read %s\n", f.getFullPathName().toRawUTF8()); return b; }
    b.setSize ((int) r->numChannels, (int) r->lengthInSamples); r->read (&b, 0, (int) r->lengthInSamples, 0, true, true); sr = r->sampleRate;
    return b;
}

// which take, preset (nullptr = BEFORE / bypassed), caption when bypassed
struct Seg { bool rap; const char* preset; };
static const Seg segs[] = {
    { false, nullptr }, { false, "Pop Shine" }, { false, "Radio Ready" }, { false, "Intimate Close" }, { false, "Big Chorus Lead" },
    { false, "Ballad Glow" }, { false, "Silky R&B" }, { false, "Gospel Stack" }, { false, "Rock Lead" }, { false, "Dream Pop Haze" },
    { false, "EDM Topline" }, { false, "House Diva" }, { false, "Trance Angel" }, { false, "Harmony Pad" }, { false, "Infinite Wash" },
    { false, "Robot Crush" },
    { true, nullptr }, { true, "Rap Upfront" }, { true, "Trap Lead" }, { true, "Boom Bap Grit" }, { true, "Drill Dark" },
    { true, "Telephone" }, { true, "Old Radio" }, { true, "Megaphone" }, { true, "Podcast Clean" },
};

static constexpr int W = 1080, EH = 700, CAP = 100, H = EH + CAP, FPS = 30;
static constexpr double SR = 48000.0, SEG = 6.5;
static constexpr int SPF = (int) (SR / FPS), BS = SPF / 4;

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc < 5) { printf ("usage: VPDemo outDir sung.wav rap.wav drums.wav\n"); return 2; }
    const juce::File out (argv[1]); out.createDirectory();
    double s1 = 0, s2 = 0, s3 = 0;
    auto sung = load (juce::File (argv[2]), s1), rap = load (juce::File (argv[3]), s2), drums = load (juce::File (argv[4]), s3);
    if (sung.getNumSamples() == 0 || rap.getNumSamples() == 0 || drums.getNumSamples() == 0) return 1;
    if (s1 != SR || s2 != SR || s3 != SR) { printf ("all inputs must be 48 kHz\n"); return 1; }

    const juce::String vout = out.getChildFile ("demo_v.mp4").getFullPathName();
    const juce::String cmd = "PATH=/opt/homebrew/bin:/usr/local/bin:$PATH ffmpeg -hide_banner -loglevel error -y -f rawvideo -pix_fmt bgra -s "
                             + juce::String (W) + "x" + juce::String (H) + " -r " + juce::String (FPS)
                             + " -i - -c:v libx264 -preset slow -crf 20 -pix_fmt yuv420p \"" + vout + "\"";
    FILE* ff = popen (cmd.toRawUTF8(), "w");
    if (! ff) return 1;

    const int nSeg = (int) std::size (segs), segLen = (int) (SEG * SR);
    juce::AudioBuffer<float> all (2, nSeg * segLen + SPF); all.clear();
    std::vector<uint8_t> rows ((size_t) W * H * 4);
    int w = 0, bedPos = 0;
    FakeHead head;

    for (auto& s : segs)
    {
        VocalPunchProcessor proc;
        proc.setPlayHead (&head);
        int pi = -1;
        if (s.preset) for (int i = 0; i < proc.getNumPrograms(); ++i) if (proc.getProgramName (i) == s.preset) pi = i;
        if (s.preset && pi < 0) { printf ("no preset %s\n", s.preset); continue; }
        if (pi >= 0) proc.setCurrentProgram (pi);
        if (auto* byp = proc.apvts.getParameter ("bypass")) byp->setValueNotifyingHost (s.preset ? 0.0f : 1.0f);
        proc.prepareToPlay (SR, BS);
        std::unique_ptr<juce::AudioProcessorEditor> ed (proc.createEditor());
        ed->setSize (W, EH);
        auto* edv = dynamic_cast<VocalPunchEditor*> (ed.get());
        const auto& src = s.rap ? rap : sung;
        juce::String big, small;
        if (s.preset) { const auto& pr = vpunch::presets()[(size_t) pi]; big = juce::String (pr.name) + "   \xc2\xb7   " + pr.category; small = pr.tip; }
        else { big = juce::String::fromUTF8 (s.rap ? "BEFORE: the raw rap take (bypassed)" : "BEFORE: the raw sung take (bypassed)"); small = "Uneven, rumbly and flat. Now the same take through one VocalPunch preset after another"; }
        printf ("%s\n", big.toRawUTF8()); fflush (stdout);

        const int frames = (int) std::lround (SEG * FPS);
        const int lead = (int) (0.25 * SR);   // a moment of beat before the voice
        int vpos = -lead;
        const int segStart = w;
        juce::AudioBuffer<float> buf (2, BS); juce::MidiBuffer midi;
        for (int f = 0; f < frames; ++f)
        {
            for (int b = 0; b < SPF / BS; ++b)
            {
                buf.clear();
                for (int i = 0; i < BS; ++i)
                {
                    const int k = vpos + i;
                    const float v = (k >= 0 && k < src.getNumSamples()) ? src.getSample (0, k) : 0.0f;
                    buf.setSample (0, i, v); buf.setSample (1, i, v);
                }
                vpos += BS;
                proc.processBlock (buf, midi);
                for (int c = 0; c < 2; ++c)
                {
                    all.copyFrom (c, w, buf, c, 0, BS);
                    for (int i = 0; i < BS; ++i)
                        all.addSample (c, w + i, 0.32f * drums.getSample (c % drums.getNumChannels(), (bedPos + i) % drums.getNumSamples()));
                }
                w += BS; bedPos += BS; head.sec += BS / SR;
            }
            if (edv) edv->timerCallback();
            const float t = (float) f / FPS;
            juce::Image frame (juce::Image::ARGB, W, H, true, juce::SoftwareImageType());
            {
                juce::Graphics g (frame);
                g.fillAll (juce::Colour (0xff0b0b14));
                g.drawImageAt (ed->createComponentSnapshot (ed->getLocalBounds(), true, 1.0f), 0, 0);
                g.setColour (juce::Colour (0xff0b0b14)); g.fillRect (0, EH, W, CAP);
                g.setColour (juce::Colour (0xff22d3ee).withAlpha (0.6f)); g.fillRect (0, EH, W, 2);
                const float a = juce::jlimit (0.0f, 1.0f, t / 0.4f);
                g.setColour (juce::Colour (0xfff5c542).withAlpha (a));
                g.setFont (juce::Font (juce::FontOptions (32.0f, juce::Font::bold)));
                g.drawText (big, 0, EH + 12, W, 40, juce::Justification::centred);
                g.setColour (juce::Colour (0xffff4fa3).withAlpha (a));
                g.setFont (juce::Font (juce::FontOptions (19.0f)));
                g.drawText (small, 20, EH + 56, W - 40, 30, juce::Justification::centred);
                if (! s.preset)
                    if (auto* bp = findByText (*ed, "BYPASS"))
                    {
                        auto r = ed->getLocalArea (bp->getParentComponent(), bp->getBounds()).toFloat().expanded (4.0f);
                        g.setColour (juce::Colour (0xfff5c542).withAlpha (0.55f + 0.45f * std::sin (t * 5.0f)));
                        g.drawRoundedRectangle (r, 7.0f, 3.0f);
                    }
            }
            juce::Image::BitmapData bd (frame, juce::Image::BitmapData::readOnly);
            for (int y = 0; y < H; ++y) memcpy (rows.data() + (size_t) y * W * 4, bd.getLinePointer (y), (size_t) W * 4);
            fwrite (rows.data(), 1, rows.size(), ff);
        }
        const int fade = (int) (0.04 * SR);
        for (int c = 0; c < 2; ++c) { all.applyGainRamp (c, segStart, fade, 0.0f, 1.0f); all.applyGainRamp (c, w - fade, fade, 1.0f, 0.0f); }
    }
    pclose (ff);
    float peak = 0; for (int c = 0; c < 2; ++c) peak = juce::jmax (peak, all.getMagnitude (c, 0, w));
    if (peak > 0) all.applyGain (0, w, juce::Decibels::decibelsToGain (-1.0f) / peak);
    auto wf = out.getChildFile ("demo.wav"); wf.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> wr (wav.createWriterFor (new juce::FileOutputStream (wf), SR, 2, 24, {}, 0));
    if (wr) wr->writeFromAudioSampleBuffer (all, 0, w);
    printf ("done: %.1f s\n", w / SR);
    return 0;
}
