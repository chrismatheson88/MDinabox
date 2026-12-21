#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include "../Audio/Metronome.h"
#include "../Audio/StreamingAudioTrack.h"
#include "../Audio/MidiTempoImporter.h"
#include "../Audio/PitchShiftUtils.h"
#include "../Audio/SectionJumpUtils.h"
#include "../Audio/SoftLimiter.h"
#include "../Audio/AmbientPadSynth.h"
#include "../Services/PadPackService.h"
#include "../Audio/TapTempoUtils.h"
#include "../Audio/BpmDetector.h"
#include "../Common/QrCodeGenerator.h"
#include "../Models/AvailableSections.h"
#include "../Models/ChordProParser.h"
#include "../Models/MidiBinding.h"
#include "../Database/DatabaseService.h"
#include "../Services/AudioAttachmentService.h"
#include "../Services/ChordProService.h"
#include "../Services/LibraryBackupService.h"
#include "../Services/MidiOutputService.h"
#include "../Services/StageDisplayServer.h"
#include "../Services/YouTubeStemService.h"
#include <signalsmith-stretch.h>
#include <cassert>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <cmath>
#include <mutex>

void testMetronomeCalculations() {
    std::cout << "[Test] Metronome 4/4 Timing..." << std::endl;
    tracks::Metronome met;
    met.prepare(44100.0);
    met.setTempo(120);
    met.setTimeSignature("4/4");

    assert(met.getBeatsPerBar() == 4);

    // 120 BPM at 44100 Hz: 1 beat = 44100 * 60 / 120 = 22050 samples
    // Render 1 beat
    juce::AudioBuffer<float> buffer(2, 22050);
    buffer.clear();
    met.renderBlock(buffer, 0, 22050);

    // Beat should advance
    assert(met.getCurrentBeatInBar() == 0 || met.getCurrentBeatInBar() == 1);
    assert(met.isCountIn());
    assert(std::abs(met.getTotalBarsElapsed() - 0.25) < 1e-4);

    // Advance 2.25 more bars (9 beats) -> total 2.5 bars, past 2-bar count-in
    for (int i = 0; i < 9; ++i) {
        buffer.clear();
        met.renderBlock(buffer, 0, 22050);
    }
    assert(!met.isCountIn());
    assert(std::abs(met.getTotalBarsElapsed() - 2.5) < 1e-4);

    std::cout << "[Test] Metronome 6/8 Compound Timing, Accent & Count-In..." << std::endl;
    auto requireMet = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("Metronome test failed: ") + msg);
        }
    };
    auto makeMetImpulse = [](float amp) {
        juce::AudioBuffer<float> b(1, 16);
        b.clear();
        b.setSample(0, 0, amp);
        return b;
    };

    met.prepare(44100.0);
    met.setTempo(60); // 60 dotted-quarter BPM -> 3 eighth pulses/sec -> 14700 samples per pulse
    met.setTimeSignature("6/8");
    met.setUseSectionCountIn(false);

    requireMet(met.getBeatsPerBar() == 6, "6/8 beatsPerBar should be 6");

    // 6/8 2-bar count-in pattern: 1,-,-,2,-,-,1,2,3,4,5,6
    const char* expected68Bar0[6] = { "one", "", "", "two", "", "" };
    const char* expected68Bar1[6] = { "one", "two", "three", "four", "five", "six" };
    for (int b = 0; b < 6; ++b) {
        requireMet(met.getScheduledGuideCueForBeat(0, b) == expected68Bar0[b], "6/8 bar 0 count-in mismatch");
        requireMet(met.getScheduledGuideCueForBeat(1, b) == expected68Bar1[b], "6/8 bar 1 count-in mismatch");
        requireMet(met.getScheduledGuideCueForBeat(2, b).empty(), "6/8 bar 2 should have no count-in");
    }

    // 6/8 click accent ONLY on beat 1 (beat 0), unaccented quarterClick on beats 2..6 (including beat 4)
    met.reset();
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(1.0f);
    met.setGuideGain(0.0f);
    met.setClickSubdivisions(false, false);
    met.loadClickSamples(makeMetImpulse(0.40f), makeMetImpulse(0.90f), makeMetImpulse(0.50f), makeMetImpulse(0.25f));

    const int pulse68 = 14700;
    const int bar68 = pulse68 * 6;
    juce::AudioBuffer<float> buf68(2, bar68);
    buf68.clear();
    met.renderBlock(buf68, 0, bar68);
    requireMet(std::abs(buf68.getSample(0, 0) - 0.90f) < 1e-5f, "6/8 beat 1 should be accented");
    for (int b = 1; b < 6; ++b) {
        requireMet(std::abs(buf68.getSample(0, b * pulse68) - 0.40f) < 1e-5f,
                   "6/8 beats 2..6 (including beat 4) should be unaccented");
    }

    // 6/8 with eighth subdivisions enabled: beat 1 = accent, beats 2/3/5/6 = eighth, beat 4 = unaccented quarter
    met.reset();
    met.setClickSubdivisions(true, false);
    met.setEighthClickGain(0.6f); // 0.50 * 0.6 = 0.30
    buf68.clear();
    met.renderBlock(buf68, 0, bar68);
    requireMet(std::abs(buf68.getSample(0, 0) - 0.90f) < 1e-5f, "6/8 (8ths on) beat 1 should be accent");
    requireMet(std::abs(buf68.getSample(0, 1 * pulse68) - 0.30f) < 1e-5f, "6/8 (8ths on) beat 2 should be eighth");
    requireMet(std::abs(buf68.getSample(0, 2 * pulse68) - 0.30f) < 1e-5f, "6/8 (8ths on) beat 3 should be eighth");
    requireMet(std::abs(buf68.getSample(0, 3 * pulse68) - 0.40f) < 1e-5f, "6/8 (8ths on) beat 4 should be unaccented quarter");
    requireMet(std::abs(buf68.getSample(0, 4 * pulse68) - 0.30f) < 1e-5f, "6/8 (8ths on) beat 5 should be eighth");
    requireMet(std::abs(buf68.getSample(0, 5 * pulse68) - 0.30f) < 1e-5f, "6/8 (8ths on) beat 6 should be eighth");

    // 6/8 with sections: leading 2-bar Count + Intro, plus mid-song 1-bar Count
    met.setUseSectionCountIn(true);
    met.setSections({
        { std::nullopt, "Count", 2, 0 },
        { std::nullopt, "Intro", 4, 1 },
        { std::nullopt, "Count", 1, 2 },
        { std::nullopt, "Chorus", 4, 3 }
    });
    for (int b = 0; b < 6; ++b) {
        requireMet(met.getScheduledGuideCueForBeat(0, b) == expected68Bar0[b], "6/8 section bar 0 count-in mismatch");
    }
    requireMet(met.getScheduledGuideCueForBeat(1, 0) == "section:intro", "6/8 bar 1 beat 1 should cue Intro");
    for (int b = 1; b < 6; ++b) {
        requireMet(met.getScheduledGuideCueForBeat(1, b) == expected68Bar1[b], "6/8 bar 1 beats 2..6 mismatch");
    }
    // Bar 6 is 1-bar Count right before Chorus -> Chorus, 2, 3, 4, 5, 6
    requireMet(met.getScheduledGuideCueForBeat(6, 0) == "section:chorus", "6/8 1-bar count should cue Chorus");
    for (int b = 1; b < 6; ++b) {
        requireMet(met.getScheduledGuideCueForBeat(6, b) == expected68Bar1[b], "6/8 1-bar count beats 2..6 mismatch");
    }

    std::cout << "[Test] Metronome 12/8 Compound Timing, Accent & Count-In..." << std::endl;
    met.setUseSectionCountIn(false);
    met.setClickSubdivisions(false, false);
    met.setTimeSignature("12/8");
    requireMet(met.getBeatsPerBar() == 12, "12/8 beatsPerBar should be 12");

    // 12/8 2-bar count-in pattern: 1,-,-,2,-,-,3,-,-,4,-,-,1,2,3,4,5,6,7,8,9,10,11,12
    const char* expected128Bar0[12] = {
        "one", "", "", "two", "", "", "three", "", "", "four", "", ""
    };
    const char* expected128Bar1[12] = {
        "one", "two", "three", "four", "five", "six",
        "seven", "eight", "nine", "ten", "eleven", "twelve"
    };
    for (int b = 0; b < 12; ++b) {
        requireMet(met.getScheduledGuideCueForBeat(0, b) == expected128Bar0[b], "12/8 bar 0 count-in mismatch");
        requireMet(met.getScheduledGuideCueForBeat(1, b) == expected128Bar1[b], "12/8 bar 1 count-in mismatch");
        requireMet(met.getScheduledGuideCueForBeat(2, b).empty(), "12/8 bar 2 should have no count-in");
    }

    met.reset();
    const int bar128 = pulse68 * 12;
    juce::AudioBuffer<float> buf128(2, bar128);
    buf128.clear();
    met.renderBlock(buf128, 0, bar128);
    for (int b = 0; b < 12; ++b) {
        const float expected = (b % 3 == 0) ? 0.90f : 0.40f;
        requireMet(std::abs(buf128.getSample(0, b * pulse68) - expected) < 1e-5f,
                   "12/8 should accent every 3 pulses (beats 1, 4, 7, 10)");
    }

    std::cout << "[Test] Metronome Section Count-In Alignment..." << std::endl;
    met.prepare(44100.0);
    met.setTempo(120);
    met.setTimeSignature("4/4");
    met.setUseSectionCountIn(true);

    // Case A: Leading "Count" section (2 bars) followed by Intro (4 bars) and Verse 1 (8 bars)
    std::vector<tracks::SongSection> secsWithLeadingCount = {
        { std::nullopt, "Count", 2, 0 },
        { std::nullopt, "Intro", 4, 1 },
        { std::nullopt, "Verse 1", 8, 2 }
    };
    met.setSections(secsWithLeadingCount);
    assert(met.hasLeadingCountSection());
    assert(met.getLeadingCountBars() == 2);
    assert(met.getTotalCountInFrames() == 22050 * 4 * 2);

    // Bar 0 (Count bar 1): one, [rest], two, [rest]
    assert(met.getScheduledGuideCueForBeat(0, 0) == "one");
    assert(met.getScheduledGuideCueForBeat(0, 1).empty());
    assert(met.getScheduledGuideCueForBeat(0, 2) == "two");
    assert(met.getScheduledGuideCueForBeat(0, 3).empty());

    // Bar 1 (Count bar 2, right before Intro): Intro, two, three, four (no duplicate "one" or count)
    assert(met.getScheduledGuideCueForBeat(1, 0) == "section:intro");
    assert(met.getScheduledGuideCueForBeat(1, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(1, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(1, 3) == "four");

    // Bar 2..4 (middle of Intro): click only
    assert(met.getScheduledGuideCueForBeat(2, 0).empty());
    assert(met.getScheduledGuideCueForBeat(4, 2).empty());

    // Bar 5 (bar prior to Verse 1 at Bar 6): Verse 1, two, three, four
    assert(met.getScheduledGuideCueForBeat(5, 0) == "section:verse 1");
    assert(met.getScheduledGuideCueForBeat(5, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(5, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(5, 3) == "four");

    // Case B: Leading "Intro" (4 bars), no leading count section, then mid-song 1-bar count + Pre-Chorus 1
    std::vector<tracks::SongSection> secsWithoutLeadingCount = {
        { std::nullopt, "Intro", 4, 0 },
        { std::nullopt, "count", 1, 1 },
        { std::nullopt, "Pre-Chorus 1", 8, 2 }
    };
    met.setSections(secsWithoutLeadingCount);
    assert(!met.hasLeadingCountSection());
    assert(met.getLeadingCountBars() == 0);
    assert(secsWithoutLeadingCount[1].isCountSection());
    assert(!secsWithoutLeadingCount[0].isCountSection());
    assert(secsWithoutLeadingCount[2].normalizedKey() == "pre chorus 1");

    // Prepended count-in Bar 0 = one, [rest], two, [rest]; Bar 1 = Intro, two, three, four
    assert(met.getScheduledGuideCueForBeat(0, 0) == "one");
    assert(met.getScheduledGuideCueForBeat(1, 0) == "section:intro");
    assert(met.getScheduledGuideCueForBeat(1, 1) == "two");
    // Mid-song 1-bar count at Bar 6 (directly before Pre-Chorus 1 at Bar 7): Pre-Chorus 1, two, three, four
    assert(met.getScheduledGuideCueForBeat(6, 0) == "section:pre chorus 1");
    assert(met.getScheduledGuideCueForBeat(6, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(6, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(6, 3) == "four");

    // Case C: Leading 1-bar "Count" section followed by Verse 1 -> prepends 1 bar for a full 2-bar count-in!
    std::vector<tracks::SongSection> secsWithOneBarCount = {
        { std::nullopt, "Count", 1, 0 },
        { std::nullopt, "Verse 1", 8, 1 }
    };
    met.setSections(secsWithOneBarCount);
    assert(met.hasLeadingCountSection());
    assert(met.getLeadingCountBars() == 1);
    assert(met.getPrependedCountBars() == 1);
    assert(met.getTotalCountInFrames() == 22050 * 4 * 2);
    // Timeline Bar 0 (prepended count bar 1 of 2): one, [rest], two, [rest]
    assert(met.getScheduledGuideCueForBeat(0, 0) == "one");
    assert(met.getScheduledGuideCueForBeat(0, 1).empty());
    assert(met.getScheduledGuideCueForBeat(0, 2) == "two");
    assert(met.getScheduledGuideCueForBeat(0, 3).empty());
    // Timeline Bar 1 (WAV's 1-bar Count = count bar 2 of 2): Verse 1, two, three, four
    assert(met.getScheduledGuideCueForBeat(1, 0) == "section:verse 1");
    assert(met.getScheduledGuideCueForBeat(1, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(1, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(1, 3) == "four");
    // Section spans align Count to [1, 2) and Verse 1 to [2, 10)
    auto oneBarSpans = tracks::buildSectionSpans(secsWithOneBarCount, true);
    assert(oneBarSpans.size() == 2);
    assert(oneBarSpans[0].startBar == 1 && oneBarSpans[0].endBar == 2);
    assert(oneBarSpans[1].startBar == 2 && oneBarSpans[1].endBar == 10);

    // Restore Case B for the audio render check below
    met.setSections(secsWithoutLeadingCount);

    // Verify rendered audio on Bar 1 (final bar of count-in before Intro) plays the Intro cue
    // on beat 1 (not "one"), followed by "two", "three", "four" once without duplication.
    auto makeImpulse = [](float amp) {
        juce::AudioBuffer<float> b(1, 16);
        b.clear();
        b.setSample(0, 0, amp);
        return b;
    };
    met.reset();
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(0.0f);
    met.setGuideGain(1.0f);
    met.loadVoiceWord("one", makeImpulse(0.11f));
    met.loadVoiceWord("two", makeImpulse(0.22f));
    met.loadVoiceWord("three", makeImpulse(0.33f));
    met.loadVoiceWord("four", makeImpulse(0.44f));
    met.loadSectionCue("intro", makeImpulse(0.77f));

    const int barFrames = static_cast<int>(met.getFramesPerBar());
    const int beatFrames = barFrames / 4;
    juce::AudioBuffer<float> bar0(2, barFrames);
    juce::AudioBuffer<float> bar1(2, barFrames);
    bar0.clear();
    bar1.clear();
    met.renderBlock(bar0, 0, barFrames);
    met.renderBlock(bar1, 0, barFrames);

    // Bar 0: beat 0 = "one" (0.11), beat 1 = rest (0), beat 2 = "two" (0.22), beat 3 = rest (0)
    assert(std::abs(bar0.getSample(1, 0) - 0.11f) < 1e-5f);
    assert(std::abs(bar0.getSample(1, beatFrames) - 0.0f) < 1e-5f);
    assert(std::abs(bar0.getSample(1, beatFrames * 2) - 0.22f) < 1e-5f);
    assert(std::abs(bar0.getSample(1, beatFrames * 3) - 0.0f) < 1e-5f);

    // Bar 1: beat 0 = "intro" (0.77, NOT "one" 0.11 or sum 0.88), beat 1..3 = "two", "three", "four"
    assert(std::abs(bar1.getSample(1, 0) - 0.77f) < 1e-5f);
    assert(std::abs(bar1.getSample(1, beatFrames) - 0.22f) < 1e-5f);
    assert(std::abs(bar1.getSample(1, beatFrames * 2) - 0.33f) < 1e-5f);
    assert(std::abs(bar1.getSample(1, beatFrames * 3) - 0.44f) < 1e-5f);

    // Test quarter / eighth / sixteenth click subdivisions (120 BPM 4/4 -> beat = 22050, 16th = 5512/5513)
    std::cout << "[Test] Metronome Quarter/Eighth/Sixteenth Subdivisions..." << std::endl;
    met.prepare(44100.0);
    met.setTempo(120);
    met.setTimeSignature("4/4");
    met.setUseSectionCountIn(false);
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(1.0f);
    met.setGuideGain(0.0f);
    met.loadClickSamples(makeImpulse(0.40f), makeImpulse(0.90f), makeImpulse(0.50f), makeImpulse(0.25f));

    // Eighths + Sixteenths enabled with independent fader gains
    met.setClickSubdivisions(true, true);
    met.setEighthClickGain(0.8f);     // expected 0.50 * 0.8 = 0.40
    met.setSixteenthClickGain(0.6f);  // expected 0.25 * 0.6 = 0.15

    juce::AudioBuffer<float> subBuf(2, barFrames);
    subBuf.clear();
    // Render in realistic small audio blocks (256 frames) to verify block-boundary accuracy
    for (int pos = 0; pos < barFrames; pos += 256) {
        int n = std::min(256, barFrames - pos);
        met.renderBlock(subBuf, pos, n);
    }

    // Beat 1 (start of bar): accent (0.90), e = 16th (0.15), & = 8th (0.40), a = 16th (0.15)
    // Note: TempoMap::pulseToFrame uses std::llround (22050 * 0.25 = 5512.5 -> 5513)
    const int subE = static_cast<int>(std::llround(static_cast<double>(beatFrames) * 0.25));
    const int subAnd = static_cast<int>(std::llround(static_cast<double>(beatFrames) * 0.50));
    const int subA = static_cast<int>(std::llround(static_cast<double>(beatFrames) * 0.75));
    assert(std::abs(subBuf.getSample(0, 0) - 0.90f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subE) - 0.15f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subAnd) - 0.40f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subA) - 0.15f) < 1e-5f);

    // Beat 2: quarter (0.40), e = 16th (0.15), & = 8th (0.40), a = 16th (0.15)
    assert(std::abs(subBuf.getSample(0, beatFrames) - 0.40f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, beatFrames + subE) - 0.15f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, beatFrames + subAnd) - 0.40f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, beatFrames + subA) - 0.15f) < 1e-5f);

    // Eighths OFF, Sixteenths ON -> steady 16ths on e, &, a (no gap on &)
    met.reset();
    met.setClickSubdivisions(false, true);
    subBuf.clear();
    for (int pos = 0; pos < beatFrames; pos += 256) {
        int n = std::min(256, beatFrames - pos);
        met.renderBlock(subBuf, pos, n);
    }
    assert(std::abs(subBuf.getSample(0, 0) - 0.90f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subE) - 0.15f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subAnd) - 0.15f) < 1e-5f);
    assert(std::abs(subBuf.getSample(0, subA) - 0.15f) < 1e-5f);

    // Accent OFF -> Beat 1 plays the normal quarter click (0.40) instead of accent (0.90)
    auto requireAccent = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("Metronome Accent toggle test failed: ") + msg);
    };
    met.reset();
    met.setClickAccentEnabled(false);
    met.setClickSubdivisions(false, false);
    subBuf.clear();
    for (int pos = 0; pos < barFrames; pos += 256) {
        int n = std::min(256, barFrames - pos);
        met.renderBlock(subBuf, pos, n);
    }
    requireAccent(std::abs(subBuf.getSample(0, 0) - 0.40f) < 1e-5f,
                  "4/4 beat 1 plays normal click when accent is OFF");
    requireAccent(std::abs(subBuf.getSample(0, beatFrames) - 0.40f) < 1e-5f,
                  "4/4 beat 2 plays normal click when accent is OFF");

    // 12/8 Accent OFF -> beat 1 and beat 4 both play normal click (0.40) instead of accent (0.90)
    met.setTimeSignature("12/8");
    met.setTempo(120);
    met.reset();
    met.setClickAccentEnabled(false);
    const int compoundPulse = static_cast<int>(std::llround((44100.0 * 60.0 / 120.0) / 3.0));
    juce::AudioBuffer<float> compBuf(2, compoundPulse * 4 + 64);
    compBuf.clear();
    met.renderBlock(compBuf, 0, compBuf.getNumSamples());
    requireAccent(std::abs(compBuf.getSample(0, 0) - 0.40f) < 1e-5f,
                  "12/8 beat 1 plays normal click when accent is OFF");
    requireAccent(std::abs(compBuf.getSample(0, compoundPulse * 3) - 0.40f) < 1e-5f,
                  "12/8 beat 4 plays normal click when accent is OFF");

    // Re-enabling Accent restores accent on beat 1 and beat 4
    met.reset();
    met.setClickAccentEnabled(true);
    compBuf.clear();
    met.renderBlock(compBuf, 0, compBuf.getNumSamples());
    requireAccent(std::abs(compBuf.getSample(0, 0) - 0.90f) < 1e-5f,
                  "12/8 beat 1 plays accent click when accent is ON");
    requireAccent(std::abs(compBuf.getSample(0, compoundPulse * 3) - 0.90f) < 1e-5f,
                  "12/8 beat 4 plays accent click when accent is ON");
}


void testStereoRoutingLogic() {
    std::cout << "[Test] Stereo and Mono Audio Routing Logic..." << std::endl;
    // Mock stereo track: 2 channels, 100 samples
    // Channel 0 = 0.8f (Left), Channel 1 = 0.4f (Right)
    juce::AudioBuffer<float> trackBuffer(2, 100);
    for (int i = 0; i < 100; ++i) {
        trackBuffer.setSample(0, i, 0.8f);
        trackBuffer.setSample(1, i, 0.4f);
    }

    // Case 1: 4 Hardware output channels available.
    // Track configured to output channel 0.
    // It should route:
    // Output Ch 0 = 0.8f (Left)
    // Output Ch 1 = 0.4f (Right)
    juce::AudioBuffer<float> outputBuffer(4, 100);
    outputBuffer.clear();

    int channelA = 0;
    int numOutputChannels = 4;
    float gain = 1.0f;

    if (trackBuffer.getNumChannels() >= 2) {
        if (channelA + 1 < numOutputChannels) {
            outputBuffer.addFrom(channelA, 0, trackBuffer, 0, 0, 100, gain);
            outputBuffer.addFrom(channelA + 1, 0, trackBuffer, 1, 0, 100, gain);
        } else if (channelA < numOutputChannels) {
            float half = gain * 0.5f;
            outputBuffer.addFrom(channelA, 0, trackBuffer, 0, 0, 100, half);
            outputBuffer.addFrom(channelA, 0, trackBuffer, 1, 0, 100, half);
        }
    }

    assert(std::abs(outputBuffer.getSample(0, 0) - 0.8f) < 1e-5f);
    assert(std::abs(outputBuffer.getSample(1, 0) - 0.4f) < 1e-5f);
    assert(outputBuffer.getSample(2, 0) == 0.0f);
    assert(outputBuffer.getSample(3, 0) == 0.0f);

    // Case 2: Only 1 hardware channel available (or channelA is at the boundary: e.g. ch 3 with 4 total channels)
    // Track configured to output channel 3.
    // Output Ch 3 should receive downmixed (0.8 + 0.4) * 0.5 = 0.6f!
    outputBuffer.clear();
    channelA = 3;
    if (trackBuffer.getNumChannels() >= 2) {
        if (channelA + 1 < numOutputChannels) {
            outputBuffer.addFrom(channelA, 0, trackBuffer, 0, 0, 100, gain);
            outputBuffer.addFrom(channelA + 1, 0, trackBuffer, 1, 0, 100, gain);
        } else if (channelA < numOutputChannels) {
            float half = gain * 0.5f;
            outputBuffer.addFrom(channelA, 0, trackBuffer, 0, 0, 100, half);
            outputBuffer.addFrom(channelA, 0, trackBuffer, 1, 0, 100, half);
        }
    }

    assert(std::abs(outputBuffer.getSample(3, 0) - 0.6f) < 1e-5f);

    // Case 3: Adaptive equal-power & anti-phase-safe mono summing verification
    auto computeMonoSumGains = [](float corr) {
        float posCorr = std::clamp(corr, 0.0f, 1.0f);
        float rmsSumGain = 1.0f / std::sqrt(2.0f * (1.0f + posCorr));
        float antiPhaseBlend = std::clamp(-corr, 0.0f, 1.0f);
        float gL = (1.0f - antiPhaseBlend) * rmsSumGain + antiPhaseBlend;
        float gR = (1.0f - antiPhaseBlend) * rmsSumGain;
        return std::pair<float, float>{ gL, gR };
    };

    // Centered mono (corr = +1): 0.5 * L + 0.5 * R -> unity gain
    auto [monoL, monoR] = computeMonoSumGains(1.0f);
    assert(std::abs(monoL - 0.5f) < 1e-4f && std::abs(monoR - 0.5f) < 1e-4f);

    // Uncorrelated wide stereo (corr = 0): 0.7071 * (L + R) -> equal-power RMS preservation
    auto [wideL, wideR] = computeMonoSumGains(0.0f);
    assert(std::abs(wideL - 0.70710678f) < 1e-4f && std::abs(wideR - 0.70710678f) < 1e-4f);

    // Pure anti-phase (corr = -1, R = -L): preserves L instead of cancelling to silence
    auto [antiL, antiR] = computeMonoSumGains(-1.0f);
    assert(std::abs(antiL - 1.0f) < 1e-4f && std::abs(antiR - 0.0f) < 1e-4f);

    std::cout << "[Test] Stereo routing and downmix verified successfully!" << std::endl;
}


void testPitchShiftLogic() {
    std::cout << "[Test] Pitch shift semitone math, Drum/FX exclusions, and Signalsmith Stretch alignment..." << std::endl;

    // 1. Key-to-semitone shortest interval wrapping
    assert(tracks::computeSemitoneShift("C", "C") == 0);
    assert(tracks::computeSemitoneShift("C", "D") == 2);
    assert(tracks::computeSemitoneShift("C", "B") == -1);
    assert(tracks::computeSemitoneShift("Bb", "C") == 2);
    assert(tracks::computeSemitoneShift("C#", "Db") == 0);
    assert(tracks::computeSemitoneShift("G", "Bb") == 3);
    assert(tracks::computeSemitoneShift("Am", "Cm") == 3);
    assert(tracks::computeSemitoneShift("F#", "E") == -2);

    // 1b. Major vs Minor key detection
    assert(!tracks::isMinorKey("C"));
    assert(!tracks::isMinorKey("Bb"));
    assert(!tracks::isMinorKey("F#"));
    assert(!tracks::isMinorKey("C maj"));
    assert(tracks::isMinorKey("Am"));
    assert(tracks::isMinorKey("Bbm"));
    assert(tracks::isMinorKey("F#m"));
    assert(tracks::isMinorKey("Ebm"));
    assert(tracks::isMinorKey("G minor"));

    // 2. Drum & FX channel exclusion checks
    assert(tracks::shouldExcludeFromPitchShift("Drums"));
    assert(tracks::shouldExcludeFromPitchShift("Live Drums"));
    assert(tracks::shouldExcludeFromPitchShift("Drum Loop"));
    assert(tracks::shouldExcludeFromPitchShift("Kick"));
    assert(tracks::shouldExcludeFromPitchShift("Snare"));
    assert(tracks::shouldExcludeFromPitchShift("Hi-Hat"));
    assert(tracks::shouldExcludeFromPitchShift("Overheads"));
    assert(tracks::shouldExcludeFromPitchShift("OH L"));
    assert(tracks::shouldExcludeFromPitchShift("Percussion"));
    assert(tracks::shouldExcludeFromPitchShift("Shaker"));
    assert(tracks::shouldExcludeFromPitchShift("Tambourine"));
    assert(tracks::shouldExcludeFromPitchShift("Claps"));
    assert(tracks::shouldExcludeFromPitchShift("FX"));
    assert(tracks::shouldExcludeFromPitchShift("FX 1"));
    assert(tracks::shouldExcludeFromPitchShift("FX1"));
    assert(tracks::shouldExcludeFromPitchShift("SFX"));
    assert(tracks::shouldExcludeFromPitchShift("Synth FX"));
    assert(tracks::shouldExcludeFromPitchShift("Vocal Effects"));
    assert(tracks::shouldExcludeFromPitchShift("Riser"));
    assert(tracks::shouldExcludeFromPitchShift("Click"));
    assert(tracks::shouldExcludeFromPitchShift("Guide"));

    // Harmonic / melodic stems MUST NOT be excluded
    assert(!tracks::shouldExcludeFromPitchShift("Piano"));
    assert(!tracks::shouldExcludeFromPitchShift("Keys"));
    assert(!tracks::shouldExcludeFromPitchShift("Acoustic Guitar"));
    assert(!tracks::shouldExcludeFromPitchShift("EG 1"));
    assert(!tracks::shouldExcludeFromPitchShift("Bass"));
    assert(!tracks::shouldExcludeFromPitchShift("Sub Bass"));
    assert(!tracks::shouldExcludeFromPitchShift("Synth"));
    assert(!tracks::shouldExcludeFromPitchShift("Pad"));
    assert(!tracks::shouldExcludeFromPitchShift("Organ"));
    assert(!tracks::shouldExcludeFromPitchShift("Strings"));
    assert(!tracks::shouldExcludeFromPitchShift("BGV"));

    // 3. Signalsmith Stretch latency-compensated alignment & pitch shift verification
    constexpr float kSampleRate = 44100.0f;
    constexpr int kTotalSamples = 22050; // 0.5s
    constexpr int kImpulsePos = 10000;

    signalsmith::stretch::SignalsmithStretch<float> stretch;
    stretch.presetDefault(1, kSampleRate);
    stretch.setTransposeSemitones(0.0f);

    const int totalLat = stretch.inputLatency() + stretch.outputLatency();
    std::vector<float> input(kTotalSamples + totalLat + 512, 0.0f);
    input[kImpulsePos] = 1.0f;

    // Prime with [0 .. totalLat - 1]
    std::vector<float> primeOut(static_cast<size_t>(totalLat), 0.0f);
    float* pIn[1] = { input.data() };
    float* pOut[1] = { primeOut.data() };
    stretch.process(pIn, totalLat, pOut, totalLat);

    // Process in 512-sample blocks feeding from [pos + totalLat]
    std::vector<float> output(kTotalSamples, 0.0f);
    for (int pos = 0; pos < kTotalSamples; pos += 512) {
        int n = std::min(512, kTotalSamples - pos);
        float* inPtr[1] = { input.data() + pos + totalLat };
        float* outPtr[1] = { output.data() + pos };
        stretch.process(inPtr, n, outPtr, n);
    }

    int peakIdx = 0;
    float peakVal = 0.0f;
    for (int i = 0; i < kTotalSamples; ++i) {
        if (std::abs(output[i]) > peakVal) {
            peakVal = std::abs(output[i]);
            peakIdx = i;
        }
    }
    // Verify impulse stays sample-aligned with drums/click (zero ~50ms lag)
    assert(peakVal > 0.4f);
    assert(std::abs(peakIdx - kImpulsePos) <= 128);

    // Verify +12 semitones doubles a 440 Hz sine wave to ~880 Hz (via zero-crossing count)
    stretch.reset();
    stretch.setTransposeSemitones(12.0f);
    std::vector<float> sineIn(kTotalSamples + totalLat + 512, 0.0f);
    for (size_t i = 0; i < sineIn.size(); ++i) {
        sineIn[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / kSampleRate);
    }
    pIn[0] = sineIn.data();
    stretch.process(pIn, totalLat, pOut, totalLat);
    std::vector<float> sineOut(kTotalSamples, 0.0f);
    for (int pos = 0; pos < kTotalSamples; pos += 512) {
        int n = std::min(512, kTotalSamples - pos);
        float* inPtr[1] = { sineIn.data() + pos + totalLat };
        float* outPtr[1] = { sineOut.data() + pos };
        stretch.process(inPtr, n, outPtr, n);
    }
    int crossings = 0;
    for (int i = 4000; i < 18000; ++i) {
        if (sineOut[i - 1] <= 0.0f && sineOut[i] > 0.0f) ++crossings;
    }
    double measuredHz = static_cast<double>(crossings) * kSampleRate / 14000.0;
    assert(std::abs(measuredHz - 880.0) < 35.0);

    // 4. Tempo stretch UI +/-10 BPM limits & wide DSP speed ratio support
    std::cout << "[Test] Tempo Stretch Limits, Metronome Continuity, and Time-Stretch Alignment..." << std::endl;
    {
        auto [lo120, hi120] = tracks::getAllowedTrackTempoRange(120);
        assert(lo120 == 110 && hi120 == 130);
        assert(tracks::clampTrackTempoForUi(145, 120) == 130);
        assert(tracks::clampTrackTempoForUi(95, 120) == 110);
        assert(tracks::clampTrackTempoForUi(124, 120) == 124);

        auto [lo25, hi25] = tracks::getAllowedTrackTempoRange(25);
        assert(lo25 == 20 && hi25 == 35);
        auto [lo296, hi296] = tracks::getAllowedTrackTempoRange(296);
        assert(lo296 == 286 && hi296 == 300);

        // Underlying DSP engine ratio supports far beyond +/-10 BPM (0.25x to 4.0x)
        assert(std::abs(tracks::computeTempoSpeedRatio(120, 180) - 1.5) < 1e-6);
        assert(std::abs(tracks::computeTempoSpeedRatio(120, 60) - 0.5) < 1e-6);
        assert(std::abs(tracks::computeTempoSpeedRatio(120, 240) - 2.0) < 1e-6);
    }

    // 5. Metronome live tempo change preserves exact bar position (zero jump)
    {
        tracks::Metronome m;
        m.prepare(44100.0);
        m.setTempo(120);
        m.setTimeSignature("4/4");
        const int64_t fpb120 = m.getFramesPerBar();
        assert(m.getFramesPerBarForTempo(120) == fpb120);

        // Advance to bar 4.5
        juce::AudioBuffer<float> tmp(2, static_cast<int>(fpb120 / 2));
        for (int i = 0; i < 9; ++i) {
            tmp.clear();
            m.renderBlock(tmp, 0, tmp.getNumSamples());
        }
        assert(std::abs(m.getTotalBarsElapsed() - 4.5) < 1e-4);

        // Change tempo live to 128 BPM -> bar position must remain 4.5!
        m.setTempo(128);
        assert(std::abs(m.getTotalBarsElapsed() - 4.5) < 1e-3);
        assert(m.getFramesPerBarForTempo(120) == fpb120);
        assert(m.getFramesPerBar() < fpb120);
    }

    // 6. Signalsmith Stretch time-stretch impulse alignment at 1.25x faster & 0.80x slower (beyond +/-10 BPM!)
    auto verifyTimeStretchRate = [](double exactRate, float transposeSemitones) {
        constexpr float kSr = 44100.0f;
        constexpr int kOutTotal = 24000;
        constexpr int kImpulseOutTarget = 12000;
        const int kImpulseSrcPos = static_cast<int>(std::llround(kImpulseOutTarget * exactRate));
        const int kSrcLen = static_cast<int>(std::ceil((kOutTotal + 8000) * exactRate)) + 16384;

        std::vector<float> src(static_cast<size_t>(kSrcLen), 0.0f);
        src[static_cast<size_t>(kImpulseSrcPos)] = 1.0f;

        signalsmith::stretch::SignalsmithStretch<float> st;
        st.presetDefault(1, kSr, true /* splitComputation */);
        st.setTransposeSemitones(transposeSemitones);

        const int inLat = st.inputLatency();
        const int outLat = st.outputLatency();
        const int outLatSrc = static_cast<int>(std::round(exactRate * outLat));
        const int totalLatSrc = inLat + outLatSrc;
        const int primeIn = inLat + outLatSrc;
        const int primeOut = static_cast<int>(std::round(static_cast<double>(inLat) / exactRate)) + outLat;

        std::vector<float> pOutBuf(static_cast<size_t>(primeOut), 0.0f);
        float* pIn[1] = { src.data() };
        float* pOut[1] = { pOutBuf.data() };
        st.process(pIn, primeIn, pOut, primeOut);

        int64_t inCursor = primeIn;
        std::vector<float> out(static_cast<size_t>(kOutTotal), 0.0f);
        for (int outPos = 0; outPos < kOutTotal; outPos += 512) {
            int avail = std::min(512, kOutTotal - outPos);
            int64_t blockInEnd = static_cast<int64_t>(std::llround(static_cast<double>(outPos + avail) * exactRate + totalLatSrc));
            int inCount = std::max(0, static_cast<int>(blockInEnd - inCursor));
            float* inPtr[1] = { src.data() + inCursor };
            float* outPtr[1] = { out.data() + outPos };
            st.process(inPtr, inCount, outPtr, avail);
            inCursor += inCount;
        }

        int bestIdx = 0;
        float bestVal = 0.0f;
        for (int i = 0; i < kOutTotal; ++i) {
            if (std::abs(out[static_cast<size_t>(i)]) > bestVal) {
                bestVal = std::abs(out[static_cast<size_t>(i)]);
                bestIdx = i;
            }
        }
        assert(bestVal > 0.35f);
        assert(std::abs(bestIdx - kImpulseOutTarget) <= 128);
    };

    verifyTimeStretchRate(1.25, 0.0f);  // +25% faster (e.g. 120 -> 150 BPM)
    verifyTimeStretchRate(0.80, 0.0f);  // -20% slower (e.g. 120 -> 96 BPM)
    verifyTimeStretchRate(1.08, 3.0f);  // +8% faster + +3 semitones simultaneously
}


void testQueuedSectionSkipLogic() {
    std::cout << "[Test] Queued Section Skip Navigation & Metronome Jump..." << std::endl;

    // 1. Empty sections -> does nothing
    {
        auto emptySpans = tracks::buildSectionSpans({}, false);
        auto ctx = tracks::computeSectionContext(emptySpans, 2);
        assert(!tracks::canSkipSectionInDirection(0, ctx, -1, -1));
        assert(!tracks::canSkipSectionInDirection(0, ctx, -1, 1));
        assert(tracks::computeNextQueuedSection(0, ctx, -1, -1) == -1);
        assert(tracks::computeNextQueuedSection(0, ctx, -1, 1) == -1);
    }

    // 2. Multi-section song without leading "count" section (2-bar prepended count-in)
    std::vector<tracks::SongSection> sections = {
        { std::nullopt, "Intro", 4, 0 },    // bars [2, 6)
        { std::nullopt, "Verse 1", 8, 1 },  // bars [6, 14)
        { std::nullopt, "Chorus 1", 8, 2 }, // bars [14, 22)
        { std::nullopt, "Verse 2", 8, 3 },  // bars [22, 30)
        { std::nullopt, "Chorus 2", 8, 4 }, // bars [30, 38)
        { std::nullopt, "Outro", 4, 5 }     // bars [38, 42)
    };
    const int n = static_cast<int>(sections.size());
    auto spans = tracks::buildSectionSpans(sections, false);
    assert(spans.size() == 6);
    assert(spans[0].startBar == 2 && spans[0].endBar == 6);
    assert(spans[1].startBar == 6 && spans[1].endBar == 14);
    assert(spans[5].startBar == 38 && spans[5].endBar == 42);

    // Currently in Verse 1 (bar 8): naturalNext = Chorus 1 (2), boundaryBar = 14
    auto ctxV1 = tracks::computeSectionContext(spans, 8);
    assert(ctxV1.currentSectionIndex == 1);
    assert(ctxV1.naturalNextIndex == 2);
    assert(ctxV1.boundaryBar == 14);

    // Skip forward multiple sections: Chorus 1 (natural) -> Verse 2 (3) -> Chorus 2 (4) -> Outro (5) -> clamped at 5
    int q = -1;
    q = tracks::computeNextQueuedSection(n, ctxV1, q, 1);
    assert(q == 3); // Skips Chorus 1 -> Verse 2
    q = tracks::computeNextQueuedSection(n, ctxV1, q, 1);
    assert(q == 4); // Chorus 2
    q = tracks::computeNextQueuedSection(n, ctxV1, q, 1);
    assert(q == 5); // Outro
    assert(!tracks::canSkipSectionInDirection(n, ctxV1, q, 1));
    q = tracks::computeNextQueuedSection(n, ctxV1, q, 1);
    assert(q == 5); // Still Outro

    // Skip back through queued sections back to naturalNext (clears queue), then repeat current & go to Intro
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == 4); // Chorus 2
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == 3); // Verse 2
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == -1); // Back to naturalNext (Chorus 1) -> clears queue!
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == 1); // Repeat current section (Verse 1)!
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == 0); // Intro
    assert(!tracks::canSkipSectionInDirection(n, ctxV1, q, -1));
    q = tracks::computeNextQueuedSection(n, ctxV1, q, -1);
    assert(q == 0); // Clamped at Intro

    // In Outro (last section, bar 39): naturalNext = 6 (song end)
    auto ctxOutro = tracks::computeSectionContext(spans, 39);
    assert(ctxOutro.currentSectionIndex == 5);
    assert(ctxOutro.naturalNextIndex == 6);
    assert(ctxOutro.boundaryBar == 42);
    assert(!tracks::canSkipSectionInDirection(n, ctxOutro, -1, 1));
    assert(tracks::canSkipSectionInDirection(n, ctxOutro, -1, -1));
    int qOutro = tracks::computeNextQueuedSection(n, ctxOutro, -1, -1);
    assert(qOutro == 5); // Repeat Outro
    qOutro = tracks::computeNextQueuedSection(n, ctxOutro, qOutro, -1);
    assert(qOutro == 4); // Go back to Chorus 2
    qOutro = tracks::computeNextQueuedSection(n, ctxOutro, qOutro, 1);
    assert(qOutro == 5); // Back to Outro
    qOutro = tracks::computeNextQueuedSection(n, ctxOutro, qOutro, 1);
    assert(qOutro == -1); // Back to natural song end (clears queue)

    // In prepended 2-bar count-in (bar 0): naturalNext = 0 (Intro)
    auto ctxCount = tracks::computeSectionContext(spans, 0);
    assert(ctxCount.currentSectionIndex == -1);
    assert(ctxCount.naturalNextIndex == 0);
    assert(ctxCount.boundaryBar == 2);
    assert(!tracks::canSkipSectionInDirection(n, ctxCount, -1, -1));
    assert(tracks::computeNextQueuedSection(n, ctxCount, -1, 1) == 1); // Skip Intro -> Verse 1
    assert(!tracks::canRepeatCurrentSection(n, ctxCount));
    assert(tracks::computeToggleRepeatCurrentSection(n, ctxCount, -1) == -1);

    // Repeat current section toggle: activate -> cancel -> activate while another section was queued
    assert(tracks::canRepeatCurrentSection(n, ctxV1));
    int rep = tracks::computeToggleRepeatCurrentSection(n, ctxV1, -1);
    assert(rep == 1); // Activates repeat of Verse 1
    rep = tracks::computeToggleRepeatCurrentSection(n, ctxV1, rep);
    assert(rep == -1); // Clicking again cancels
    rep = tracks::computeToggleRepeatCurrentSection(n, ctxV1, 4);
    assert(rep == 1); // Overrides queued Chorus 2 with repeat of Verse 1
    assert(tracks::canRepeatCurrentSection(n, ctxOutro));
    assert(tracks::computeToggleRepeatCurrentSection(n, ctxOutro, -1) == 5); // Repeats Outro
    assert(tracks::computeToggleRepeatCurrentSection(n, ctxOutro, 5) == -1); // Cancels Outro repeat

    // 3. Metronome queued announcement override & jumpToFrame continuity
    tracks::Metronome met;
    met.prepare(44100.0);
    met.setTempo(120);
    met.setTimeSignature("4/4");
    met.setUseSectionCountIn(true);
    met.setSections(sections);

    // Normally bar 13 (last bar of Verse 1) announces Chorus 1
    assert(met.getScheduledGuideCueForBeat(13, 0) == "section:chorus 1");
    // Override bar 13 to announce Chorus 2 instead
    met.setQueuedAnnouncementOverride(13, "chorus 2");
    assert(met.getScheduledGuideCueForBeat(13, 0) == "section:chorus 2");
    assert(met.getScheduledGuideCueForBeat(13, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(13, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(13, 3) == "four");
    met.clearQueuedAnnouncementOverride();
    assert(met.getScheduledGuideCueForBeat(13, 0) == "section:chorus 1");

    // Verify jumpToFrame preserves ringing active sample tails across the jump without cutting off
    auto makeTailSample = [](int len, float amp) {
        juce::AudioBuffer<float> b(1, len);
        for (int i = 0; i < len; ++i) b.setSample(0, i, amp);
        return b;
    };
    met.reset();
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(0.0f);
    met.setGuideGain(1.0f);
    met.loadVoiceWord("one", makeTailSample(100, 0.5f));

    // Render 40 samples (60 samples of "one" still ringing)
    juce::AudioBuffer<float> preJump(2, 40);
    preJump.clear();
    met.renderBlock(preJump, 0, 40);
    assert(std::abs(preJump.getSample(1, 0) - 0.5f) < 1e-5f);

    // Jump to bar 30 (Chorus 2 start)
    const int64_t barFrames = met.getFramesPerBar();
    met.jumpToFrame(30 * barFrames);
    assert(met.getMetronomeFrame() == 30 * barFrames);
    assert(met.getCurrentBar() == 30);

    // Next 60 samples should still contain the ringing tail of "one", then drop to 0
    juce::AudioBuffer<float> postJump(2, 80);
    postJump.clear();
    met.renderBlock(postJump, 0, 80);
    assert(std::abs(postJump.getSample(1, 0) - 0.5f) < 1e-5f);
    assert(std::abs(postJump.getSample(1, 59) - 0.5f) < 1e-5f);
    assert(std::abs(postJump.getSample(1, 60) - 0.0f) < 1e-5f);

    // Pre-play start section selection (stopped mode):
    // With leading Count: [0: Count, 1: Intro, 2: Verse 1, 3: Chorus 1, 4: Bridge, 5: Chorus 2]
    std::vector<tracks::SongSection> leadSecs = {
        { std::nullopt, "Count", 2, 0 },
        { std::nullopt, "Intro", 4, 1 },
        { std::nullopt, "Verse 1", 8, 2 },
        { std::nullopt, "Chorus 1", 8, 3 },
        { std::nullopt, "Bridge", 8, 4 },
        { std::nullopt, "Chorus 2", 8, 5 }
    };
    auto leadSpans = tracks::buildSectionSpans(leadSecs, true);
    assert(tracks::getDefaultStartSectionIndex(leadSpans) == 1);
    assert(!tracks::canStepStartSection(leadSpans, -1, -1));
    assert(tracks::canStepStartSection(leadSpans, -1, 1));
    int startSel = tracks::computeNextStartSection(leadSpans, -1, 1);
    assert(startSel == 2); // Verse 1
    startSel = tracks::computeNextStartSection(leadSpans, startSel, 1);
    assert(startSel == 3); // Chorus 1
    startSel = tracks::computeNextStartSection(leadSpans, startSel, 1);
    assert(startSel == 4); // Bridge
    startSel = tracks::computeNextStartSection(leadSpans, startSel, 1);
    assert(startSel == 5); // Chorus 2 (last)
    assert(!tracks::canStepStartSection(leadSpans, startSel, 1));
    assert(tracks::canStepStartSection(leadSpans, startSel, -1));
    // Step back down to default (-1 = start from beginning)
    startSel = tracks::computeNextStartSection(leadSpans, 2, -1);
    assert(startSel == -1);

    // Without leading Count: [0: Intro, 1: Verse 1, 2: Outro]
    std::vector<tracks::SongSection> noLeadSecs = {
        { std::nullopt, "Intro", 4, 0 },
        { std::nullopt, "Verse 1", 8, 1 },
        { std::nullopt, "Outro", 4, 2 }
    };
    auto noLeadSpans = tracks::buildSectionSpans(noLeadSecs, false);
    assert(tracks::getDefaultStartSectionIndex(noLeadSpans) == 0);
    assert(tracks::computeNextStartSection(noLeadSpans, -1, 1) == 1); // Verse 1
    assert(tracks::computeNextStartSection(noLeadSpans, 1, 1) == 2);  // Outro
    assert(tracks::computeNextStartSection(noLeadSpans, 1, -1) == -1); // Back to beginning

    // Verify jumping Metronome to (targetSpan.startBar - 1) gives the normal 1-bar section cue on beat 1
    met.reset();
    met.setSections(noLeadSecs);
    met.setUseSectionCountIn(true);
    const auto& outroSpan = noLeadSpans[2]; // Outro starts at timeline bar 14 (2 prepended + 4 + 8)
    assert(outroSpan.startBar == 14);
    const int cueBar = outroSpan.startBar - 1;
    assert(met.getScheduledGuideCueForBeat(cueBar, 0) == "section:outro");
    assert(met.getScheduledGuideCueForBeat(cueBar, 1) == "two");
    assert(met.getScheduledGuideCueForBeat(cueBar, 2) == "three");
    assert(met.getScheduledGuideCueForBeat(cueBar, 3) == "four");

    // Song end & crossfade transition planning tests (1..4 bar crossfade)
    {
        auto pStay = tracks::computeSongTransitionPlan(2, 32, tracks::SongTransitionMode::StayInCurrentSong, 2, true);
        assert(pStay.endBar == 34 && pStay.triggerBar == 34 && !pStay.isCrossfade);

        auto pCue = tracks::computeSongTransitionPlan(2, 32, tracks::SongTransitionMode::CueNextSong, 2, true);
        assert(pCue.endBar == 34 && pCue.triggerBar == 34 && !pCue.isCrossfade);

        auto pAuto = tracks::computeSongTransitionPlan(2, 32, tracks::SongTransitionMode::AutoplayNextSong, 2, true);
        assert(pAuto.endBar == 34 && pAuto.triggerBar == 34 && !pAuto.isCrossfade);

        auto pXf1 = tracks::computeSongTransitionPlan(2, 32, tracks::SongTransitionMode::Crossfade, 1, true);
        assert(pXf1.endBar == 34 && pXf1.triggerBar == 33 && pXf1.isCrossfade);

        auto pXf3 = tracks::computeSongTransitionPlan(0, 68, tracks::SongTransitionMode::Crossfade, 3, true);
        assert(pXf3.endBar == 68 && pXf3.triggerBar == 65 && pXf3.isCrossfade);

        // Values > 4 clamp to max 4 bars; values < 1 clamp to min 1 bar
        auto pXfMax = tracks::computeSongTransitionPlan(0, 68, tracks::SongTransitionMode::Crossfade, 9, true);
        assert(pXfMax.endBar == 68 && pXfMax.triggerBar == 64 && pXfMax.isCrossfade);
        auto pXfMin = tracks::computeSongTransitionPlan(0, 68, tracks::SongTransitionMode::Crossfade, 0, true);
        assert(pXfMin.endBar == 68 && pXfMin.triggerBar == 67 && pXfMin.isCrossfade);

        // Last song in set (hasNextSong = false): never crossfades early
        auto pLast = tracks::computeSongTransitionPlan(0, 68, tracks::SongTransitionMode::Crossfade, 4, false);
        assert(pLast.endBar == 68 && pLast.triggerBar == 68 && !pLast.isCrossfade);

        // Very short 2-bar song with Crossfade 4 bars clamps cleanly so at least 1 bar plays first
        auto pShort = tracks::computeSongTransitionPlan(2, 2, tracks::SongTransitionMode::Crossfade, 4, true);
        assert(pShort.endBar == 4 && pShort.triggerBar == 3 && pShort.isCrossfade);
    }
}


void testStreamingAudioTrack() {
    std::cout << "[Test] StreamingAudioTrack Chunked Disk Streaming, Boundaries & Eviction..." << std::endl;
    namespace fs = std::filesystem;

    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("StreamingAudioTrack test failed: ") + msg);
        }
    };

    auto tmpDir = fs::temp_directory_path() / "tracks_streaming_unit_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir);

    // 1. Write a multi-chunk stereo 16-bit WAV (~2.7 chunks = 176,400 samples = 4.0s @ 44.1kHz)
    //    with distinct amplitude profile (quiet intro, loud middle, silent tail) and deterministic sine waves.
    const int totalSamples = 176400;
    const double sr = 44100.0;
    juce::AudioBuffer<float> refBuf(2, totalSamples);
    for (int i = 0; i < totalSamples; ++i) {
        float amp = 0.0f;
        if (i < 44100) amp = 0.25f;
        else if (i < 132300) amp = 0.85f;
        else amp = 0.0f;
        const float phaseL = static_cast<float>(2.0 * 3.14159265358979323846 * 440.0 * i / sr);
        const float phaseR = static_cast<float>(2.0 * 3.14159265358979323846 * 660.0 * i / sr);
        refBuf.setSample(0, i, amp * std::sin(phaseL));
        refBuf.setSample(1, i, amp * std::cos(phaseR));
    }

    auto wavPath = tmpDir / "stream_test.wav";
    {
        juce::WavAudioFormat wavFormat;
        juce::File outFile(wavPath.string());
        std::unique_ptr<juce::FileOutputStream> fos(outFile.createOutputStream());
        require(fos != nullptr && fos->openedOk(), "createOutputStream");
        std::unique_ptr<juce::AudioFormatWriter> writer(
            wavFormat.createWriterFor(fos.get(), sr, 2, 16, {}, 0));
        require(writer != nullptr, "createWriterFor");
        fos.release(); // owned by writer now
        const bool wroteOk = writer->writeFromAudioSampleBuffer(refBuf, 0, totalSamples);
        require(wroteOk, "writeFromAudioSampleBuffer");
    }

    auto stream = tracks::StreamingAudioTrack::createFromFile(wavPath.string());
    require(stream != nullptr, "createFromFile wav");
    require(stream->getNumChannels() == 2, "numChannels == 2");
    require(stream->getTotalSamples() == totalSamples, "totalSamples match");
    require(stream->getTotalChunks() == 3, "totalChunks == 3");

    // Only Chunk 0 should be resident initially (low RAM!)
    require(stream->hasChunk(0), "chunk 0 pinned");
    require(!stream->hasChunk(1), "chunk 1 not loaded initially");
    require(!stream->hasChunk(2), "chunk 2 not loaded initially");

    // Waveform envelope should capture quiet intro, loud middle, and silent tail
    require(stream->getWaveformBin(64) > 0.12f && stream->getWaveformBin(64) < 0.35f, "quiet intro bin");
    require(stream->getWaveformBin(256) > 0.50f, "loud middle bin");
    require(stream->getWaveformBin(480) < 0.01f, "silent tail bin");

    // Stream chunks 1 and 2 via reader, then verify sample-accurate reads across chunk boundaries
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(juce::File(wavPath.string())));
    require(reader != nullptr, "open wav reader");
    juce::AudioBuffer<float> readScratch(2, tracks::StreamingAudioTrack::kChunkSamples);

    int loadedCount = 0;
    while (true) {
        int64_t nextChunk = stream->findNextChunkToLoadAndEvict(true);
        if (nextChunk <= 0) break;
        const bool ok = stream->loadChunkFromReader(nextChunk, *reader, readScratch);
        require(ok, "loadChunkFromReader");
        ++loadedCount;
    }
    require(loadedCount == 2, "loaded 2 chunks");
    require(stream->hasChunk(1) && stream->hasChunk(2), "chunks 1 and 2 resident");

    // Verify reads straddling Chunk 0->1 boundary (65536) and Chunk 1->2 boundary (131072)
    auto verifyRange = [&](int64_t startF, int count) {
        int seen = 0;
        stream->forEachSlice(startF, count, [&](const int16_t* sL, const int16_t* sR, int off, int len) {
            require(sL != nullptr && sR != nullptr, "non-null stereo pointers");
            for (int i = 0; i < len; ++i) {
                const int idx = static_cast<int>(startF) + off + i;
                const float gotL = static_cast<float>(sL[i]) / 32768.0f;
                const float gotR = static_cast<float>(sR[i]) / 32768.0f;
                require(std::abs(gotL - refBuf.getSample(0, idx)) < 0.002f, "left sample match");
                require(std::abs(gotR - refBuf.getSample(1, idx)) < 0.002f, "right sample match");
            }
            seen += len;
        });
        require(seen == count, "full slice coverage");
    };

    verifyRange(0, 512);
    verifyRange(tracks::StreamingAudioTrack::kChunkSamples - 128, 512);
    verifyRange(tracks::StreamingAudioTrack::kChunkSamples * 2 - 64, 256);

    // Trimming on stop frees non-zero chunks while keeping Chunk 0 pinned
    stream->trimToIntroOnly();
    require(stream->hasChunk(0), "chunk 0 stays pinned after trim");
    require(!stream->hasChunk(1), "chunk 1 evicted on trim");
    require(!stream->hasChunk(2), "chunk 2 evicted on trim");

    // Verify compressed M4A streaming creation works cleanly too
    auto clickM4aDir = fs::current_path() / "assets" / "clicks" / "Classic";
    if (fs::exists(clickM4aDir)) {
        for (const auto& entry : fs::directory_iterator(clickM4aDir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".m4a") {
                auto m4aStream = tracks::StreamingAudioTrack::createFromFile(entry.path().string());
                require(m4aStream != nullptr, "createFromFile m4a");
                require(m4aStream->getTotalSamples() > 0, "m4a totalSamples > 0");
                require(m4aStream->hasChunk(0), "m4a chunk 0 pinned");
                break;
            }
        }
    }

    // Verify 44.1 kHz -> 48 kHz phase-locked resampling keeps exact timing across chunk boundaries
    {
        auto stream48 = tracks::StreamingAudioTrack::createFromFile(wavPath.string(), 48000.0);
        require(stream48 != nullptr, "createFromFile 48kHz resampled");
        const int64_t expected48Samples = static_cast<int64_t>(std::llround(static_cast<double>(totalSamples) * 48000.0 / 44100.0));
        require(std::abs(stream48->getTotalSamples() - expected48Samples) <= 1, "48kHz totalSamples matches 4.0s duration");
        require(std::abs(stream48->getSampleRate() - 48000.0) < 0.1, "48kHz sample rate reported");

        // Load chunks 1 & 2 and verify the 440 Hz sine phase is exact across Chunk 0->1 boundary (65536 @ 48 kHz = 1.3653s)
        std::unique_ptr<juce::AudioFormatReader> r48(fm.createReaderFor(juce::File(wavPath.string())));
        require(r48 != nullptr, "open wav reader for 48kHz resample");
        while (true) {
            int64_t nc = stream48->findNextChunkToLoadAndEvict(true);
            if (nc <= 0) break;
            require(stream48->loadChunkFromReader(nc, *r48, readScratch), "load resampled chunk");
        }
        const int64_t testStart = tracks::StreamingAudioTrack::kChunkSamples - 64; // straddles chunk 0->1 @ 48 kHz (in loud middle region > 1.0s)
        stream48->forEachSlice(testStart, 128, [&](const int16_t* sL, const int16_t* sR, int off, int len) {
            require(sL != nullptr && sR != nullptr, "resampled stereo slices");
            for (int i = 0; i < len; ++i) {
                const double tSec = static_cast<double>(testStart + off + i) / 48000.0;
                const float expL = 0.85f * std::sin(static_cast<float>(2.0 * 3.14159265358979323846 * 440.0 * tSec));
                const float expR = 0.85f * std::cos(static_cast<float>(2.0 * 3.14159265358979323846 * 660.0 * tSec));
                const float gotL = static_cast<float>(sL[i]) / 32768.0f;
                const float gotR = static_cast<float>(sR[i]) / 32768.0f;
                require(std::abs(gotL - expL) < 0.01f, "48kHz resampled left phase-locked across boundary");
                require(std::abs(gotR - expR) < 0.01f, "48kHz resampled right phase-locked across boundary");
            }
        });
    }

    fs::remove_all(tmpDir, ec);
}


void testDirectSectionJumpLogic() {
    std::cout << "[Test] Direct Section Jump (Pre-Play & Live Queue/Repeat/Cancel)..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("DirectSectionJump test failed: ") + msg);
        }
    };

    std::vector<tracks::SongSection> secs = {
        { std::nullopt, "Count", 1, 0 },
        { std::nullopt, "Intro", 4, 1 },
        { std::nullopt, "Verse 1", 8, 2 },
        { std::nullopt, "Chorus 1", 8, 3 },
        { std::nullopt, "Bridge", 8, 4 }
    };
    auto spans = tracks::buildSectionSpans(secs, true);
    require(spans.size() == 5, "5 spans built");

    // Pre-play direct selection (baseIdx = 1 = Intro)
    require(tracks::computeDirectStartSection(spans, -1, 0) == -1, "clicking leading Count stays normal start");
    require(tracks::computeDirectStartSection(spans, -1, 1) == -1, "clicking default Intro stays normal start");
    require(tracks::computeDirectStartSection(spans, -1, 3) == 3, "clicking Chorus 1 selects Chorus 1");
    require(tracks::computeDirectStartSection(spans, 3, 4) == 4, "clicking Bridge switches selection to Bridge");
    require(tracks::computeDirectStartSection(spans, 4, 4) == -1, "clicking already-selected Bridge toggles off");

    // Live playback direct queueing while inside Intro (bars 1..4 -> ctx: current=1, naturalNext=2)
    auto ctxIntro = tracks::computeSectionContext(spans, 2);
    require(ctxIntro.currentSectionIndex == 1 && ctxIntro.naturalNextIndex == 2, "context inside Intro");
    require(tracks::computeDirectQueuedSection(5, ctxIntro, -1, 4) == 4, "clicking Bridge queues Bridge");
    require(tracks::computeDirectQueuedSection(5, ctxIntro, 4, 4) == -1, "clicking already-queued Bridge cancels");
    require(tracks::computeDirectQueuedSection(5, ctxIntro, 4, 2) == -1, "clicking natural next (Verse 1) cancels override");
    require(tracks::computeDirectQueuedSection(5, ctxIntro, -1, 1) == 1, "clicking current section (Intro) queues repeat");
    require(tracks::computeDirectQueuedSection(5, ctxIntro, 1, 1) == -1, "clicking current section again cancels repeat");
}


void testClickLoopBackToStart() {
    std::cout << "[Test] Click-Only Back to Start (Temp Cancel Loop, Bar-End Restart & Reinstate)..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("ClickLoopBackToStart test failed: ") + msg);
        }
    };

    tracks::ClickLoopController ctrl;
    ctrl.onPlayStarted(false);
    require(ctrl.loopEnabled && !ctrl.restartQueued && ctrl.stopBar == -1, "initial click loop active");

    // Ignored when stopped, paused, or in structured timeline mode
    require(!ctrl.toggleBackToStart(false, false, false, 3), "ignored when stopped");
    require(!ctrl.toggleBackToStart(true, true, false, 3), "ignored when paused");
    require(!ctrl.toggleBackToStart(true, false, true, 3), "ignored in structured mode");
    require(ctrl.loopEnabled && !ctrl.restartQueued, "state unchanged when ignored");

    // Trigger Back to Start while looping in bar 4 -> temporarily cancels loop, queues restart at bar 5
    require(ctrl.toggleBackToStart(true, false, false, 4), "queues restart in bar 4");
    require(ctrl.restartQueued, "restartQueued should be true");
    require(ctrl.restartBoundaryBar == 5, "restart boundary should be end of bar 4 (bar 5)");
    require(!ctrl.loopEnabled, "loop should be temporarily cancelled");
    require(ctrl.stopBar == -1, "stopBar should stay -1 so playback restarts instead of stopping");

    // Simulate bar-end transition on Metronome (120 BPM 4/4 -> 88200 samples/bar)
    auto makeImpulse = [](float amp) {
        juce::AudioBuffer<float> b(1, 32);
        b.clear();
        b.setSample(0, 0, amp);
        return b;
    };
    tracks::Metronome met;
    met.prepare(44100.0);
    met.setTempo(120);
    met.setTimeSignature("4/4");
    met.setUseSectionCountIn(false);
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(1.0f);
    met.setGuideGain(1.0f);
    met.loadClickSamples(makeImpulse(0.40f), makeImpulse(0.90f));
    met.loadVoiceWord("one", makeImpulse(0.75f));

    const int barFrames = static_cast<int>(met.getFramesPerBar());
    met.jumpToFrame(static_cast<int64_t>(barFrames) * 5 - 128);

    // Render last 128 samples of bar 4, then jumpToFrame(0) and execute restart, then render 128 samples of bar 0
    juce::AudioBuffer<float> out(2, 256);
    out.clear();
    met.renderBlock(out, 0, 128);
    require(met.getMetronomeFrame() == static_cast<int64_t>(barFrames) * 5, "reached exact bar 5 boundary");

    met.jumpToFrame(0);
    ctrl.onRestartExecuted();
    require(!ctrl.restartQueued && ctrl.restartBoundaryBar == -1, "restart cleared after execution");
    require(ctrl.loopEnabled && ctrl.stopBar == -1, "loop reinstated after restart");

    met.renderBlock(out, 128, 128);
    // Exact sample 128 must have Bar 0 Beat 0 Accent Click (0.90) and Count-In "one" (0.75)
    require(std::abs(out.getSample(0, 128) - 0.90f) < 1e-5f, "accent click fired at exact restart boundary");
    require(std::abs(out.getSample(1, 128) - 0.75f) < 1e-5f, "count-in 'one' fired at exact restart boundary");
    require(met.isCountIn(), "metronome is back inside count-in");

    // Toggling Back to Start a second time before bar end cancels restart and restores loop immediately
    require(ctrl.toggleBackToStart(true, false, false, 6), "queues restart in bar 6");
    require(ctrl.restartQueued && !ctrl.loopEnabled, "queued & loop paused");
    require(!ctrl.toggleBackToStart(true, false, false, 6), "second click cancels restart");
    require(!ctrl.restartQueued && ctrl.loopEnabled && ctrl.stopBar == -1, "loop restored on cancel");

    // Clicking Loop button while restart is queued cancels restart and keeps looping
    require(ctrl.toggleBackToStart(true, false, false, 6), "queues restart again");
    ctrl.setLoopEnabled(true, true, 6);
    require(!ctrl.restartQueued && ctrl.loopEnabled && ctrl.stopBar == -1, "setLoopEnabled cancels restart");

    // When loop was already OFF, Back to Start restarts from count-in and REACTIVATES loop ON
    ctrl.setLoopEnabled(false, true, 4);
    require(!ctrl.loopEnabled && ctrl.stopBar == 5, "loop off schedules stop at bar 5");
    require(ctrl.toggleBackToStart(true, false, false, 4), "queues restart while loop off");
    require(ctrl.stopBar == -1 && ctrl.restartBoundaryBar == 5, "restart overrides stop");
    ctrl.onRestartExecuted();
    require(!ctrl.restartQueued && ctrl.loopEnabled && ctrl.stopBar == -1, "loop reactivated after restart");
}


void testPreSongSectionLoopAndAudioGate() {
    std::cout << "[Test] Pre Song Section (Default Loop, Manual Count, Audio Gate & Cut-Off)..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) {
            throw std::runtime_error(std::string("PreSong test failed: ") + msg);
        }
    };

    namespace fs = std::filesystem;

    // 1. Model & SectionSpan checks
    std::vector<tracks::SongSection> secs = {
        { std::nullopt, "Pre Song", 2, 0 },
        { std::nullopt, "Count", 1, 1 },
        { std::nullopt, "Intro", 4, 2 }
    };
    require(secs[0].isPreSongSection(), "Pre Song recognized");
    require(!secs[1].isPreSongSection() && secs[1].isCountSection(), "Count recognized");
    require(tracks::computeLeadingPreSongBars(secs) == 2, "leading Pre Song bars == 2");
    require(tracks::computePostPreSongCountBars(secs) == 1, "post Pre Song Count bars == 1");

    // Track section duplicate & drag-and-drop reorder helpers
    {
        std::vector<tracks::SongSection> editSecs = {
            { std::nullopt, "Intro", 4, 0 },
            { std::nullopt, "Verse 1", 8, 1 },
            { std::nullopt, "Chorus 1", 8, 2 },
            { std::nullopt, "Ending", 4, 3 }
        };
        const int dupIdx = tracks::duplicateSectionAt(editSecs, 2);
        require(dupIdx == 3 && editSecs.size() == 5, "duplicateSectionAt inserts directly below");
        require(editSecs[3].name == "Chorus 1" && editSecs[3].lengthBars == 8, "duplicate copies name & bar length");
        require(editSecs[4].name == "Ending" && editSecs[4].orderIndex == 4, "following rows reindexed cleanly");

        // Drag row 0 ("Intro") down to slot 3 (between Chorus 1 copies) -> dest index 2
        const int movedDown = tracks::reorderSectionToInsertionSlot(editSecs, 0, 3);
        require(movedDown == 2 && editSecs[2].name == "Intro" && editSecs[0].name == "Verse 1",
                "drag down reorders cleanly");
        // Drag row 4 ("Ending") up to slot 0 (top) -> dest index 0
        const int movedUp = tracks::reorderSectionToInsertionSlot(editSecs, 4, 0);
        require(movedUp == 0 && editSecs[0].name == "Ending" && editSecs[1].name == "Verse 1",
                "drag up reorders cleanly");
        for (size_t i = 0; i < editSecs.size(); ++i) {
            require(editSecs[i].orderIndex == static_cast<int>(i), "orderIndex contiguous after drag");
        }
    }

    // Pre Song must never normalize to "pre chorus" or match any ChordPro section (even when Pre-Chorus exists)
    require(tracks::ChordProParser::normalizeSectionKey("Pre Song") == "pre song",
            "Pre Song normalizes to 'pre song', not 'pre chorus'");
    {
        const auto cpDoc = tracks::ChordProParser::parse(
            "Pre-Chorus:\n[G]Lift it up\nVerse 1:\n[C]Hello world\n");
        const auto cpSecs = tracks::ChordProParser::extractSections(cpDoc);
        require(tracks::ChordProParser::matchSectionIndex(cpSecs, "Pre Song") == -1,
                "Pre Song never matches Pre-Chorus or any lyrics");
    }

    // Chords-over-lyrics detection & conversion to ChordPro
    {
        using P = tracks::ChordProParser;
        require(P::isValidChordToken("G") && P::isValidChordToken("Ab/Eb") &&
                    P::isValidChordToken("F#m7b5") && P::isValidChordToken("Csus4") &&
                    P::isValidChordToken("Dadd9") && P::isValidChordToken("G(add9)") &&
                    P::isValidChordToken("C6/9") && P::isValidChordToken("N.C."),
                "valid chord tokens accepted");
        require(!P::isValidChordToken("And") && !P::isValidChordToken("Do") &&
                    !P::isValidChordToken("Amaze") && !P::isValidChordToken("a") &&
                    !P::isValidChordToken("am") && !P::isValidChordToken("Verse"),
                "ordinary English words rejected as chords");

        // 1. Existing ChordPro file must NOT be re-converted
        const std::string alreadyCp =
            "{t: I Stand Amazed}\n{st: Charles H. Gabriel}\n{key: Ab}\n\n"
            "V1:\nI [Ab]stand amazed in the presence\nOf [Eb]Jesus the Naza[Ab]rene,\n";
        auto unchanged = P::convertToChordProIfNeeded(alreadyCp);
        require(!unchanged.wasConverted && unchanged.chordProText == alreadyCp,
                "already-ChordPro file left untouched");

        // 2. Chords-over-lyrics plain text (with [Verse 1]/[Chorus] bracketed headers) MUST be detected & converted
        const std::string chordsOverLyrics =
            "Amazing Grace\n"
            "John Newton\n"
            "Key: G | Tempo: 72 | Time: 3/4\n"
            "Capo 2\n\n"
            "[Intro]\n"
            "| G  D/F# | Em7  C2 |\n\n"
            "[Verse 1]\n"
            "  Ab\n"
            "I stand amazed in the presence\n"
            "   Eb            Ab\n"
            "Of Jesus the Nazarene,\n\n"
            "[Chorus]\n"
            "G            C\n"
            "My chains are gone   D\n";

        require(!P::isChordProFormat(chordsOverLyrics),
                "chords-over-lyrics with [Verse 1] headers is NOT misclassified as ChordPro");
        auto conv = P::convertToChordProIfNeeded(chordsOverLyrics);
        require(conv.wasConverted, "chords-over-lyrics file converted to ChordPro");
        require(P::isChordProFormat(conv.chordProText), "converted output is valid ChordPro");

        const auto parsed = P::parse(conv.chordProText);
        require(parsed.title == "Amazing Grace", "converted title parsed");
        require(parsed.artist == "John Newton", "converted artist parsed");
        require(parsed.key == "G", "converted key parsed");
        require(parsed.tempo == "72", "converted tempo parsed");
        require(parsed.timeSignature == "3/4", "converted time signature parsed");
        require(parsed.capo == "2", "converted capo parsed");
        require(conv.chordProText.find("I [Ab]stand amazed in the presence") != std::string::npos,
                "Ab chord merged at exact column 2");
        require(conv.chordProText.find("Of [Eb]Jesus the Naza[Ab]rene,") != std::string::npos,
                "Eb and Ab chords merged at exact columns");
        require(conv.chordProText.find("| [G] [D/F#] | [Em7] [C2] |") != std::string::npos,
                "standalone instrumental chord progression converted cleanly");

        // 3. Lossless inline chord line parsing/serialization & key-aware common chord palette
        const std::string utf8Line = "[G]Don\xE2\x80\x99t [D/F#]stop be[Em7]lieving [C2]";
        const auto parsedInline = P::parseInlineChordLine(utf8Line);
        require(parsedInline.plainLyrics == "Don\xE2\x80\x99t stop believing ",
                "parseInlineChordLine extracts clean UTF-8 lyric text");
        require(parsedInline.anchors.size() == 4 &&
                    parsedInline.anchors[0].chord == "G" && parsedInline.anchors[0].bytePos == 0 &&
                    parsedInline.anchors[1].chord == "D/F#" &&
                    parsedInline.anchors[2].chord == "Em7" &&
                    parsedInline.anchors[3].chord == "C2" &&
                    parsedInline.anchors[3].bytePos == parsedInline.plainLyrics.size(),
                "parseInlineChordLine captures exact chord byte positions");
        require(P::serializeInlineChordLine(parsedInline.plainLyrics, parsedInline.anchors) == utf8Line,
                "serializeInlineChordLine round-trips losslessly with UTF-8");

        const std::string chordOnlyLine = "[G]   [D/F#]   [Em7]   [C2]";
        const auto parsedChordOnly = P::parseInlineChordLine(chordOnlyLine);
        require(P::serializeInlineChordLine(parsedChordOnly.plainLyrics, parsedChordOnly.anchors) == chordOnlyLine,
                "chord-only line round-trips losslessly");

        const auto gPalette = P::getCommonChordsForKey("G");
        auto containsChord = [](const std::vector<std::string>& list, const std::string& c) {
            return std::find(list.begin(), list.end(), c) != list.end();
        };
        require(containsChord(gPalette, "G") && containsChord(gPalette, "Am") &&
                    containsChord(gPalette, "Bm") && containsChord(gPalette, "C") &&
                    containsChord(gPalette, "D") && containsChord(gPalette, "Em") &&
                    containsChord(gPalette, "G/B") && containsChord(gPalette, "D/F#") &&
                    containsChord(gPalette, "C2") && containsChord(gPalette, "Em7"),
                "key of G palette contains diatonic triads and common slash/colour chords");

        const auto ebPalette = P::getCommonChordsForKey("Eb");
        require(containsChord(ebPalette, "Eb") && containsChord(ebPalette, "Fm") &&
                    containsChord(ebPalette, "Ab") && containsChord(ebPalette, "Bb") &&
                    containsChord(ebPalette, "Cm") && containsChord(ebPalette, "Eb/G") &&
                    containsChord(ebPalette, "Bb/D"),
                "key of Eb palette uses flat spellings");

        const auto emPalette = P::getCommonChordsForKey("Em");
        require(!emPalette.empty() && emPalette.front() == "Em" &&
                    containsChord(emPalette, "G") && containsChord(emPalette, "C") &&
                    containsChord(emPalette, "D") && containsChord(emPalette, "Am"),
                "minor key Em palette contains natural minor diatonic chords");

        // 4. Concatenated chords ("Dsus4D", "Gsus4G", "Em7D", "C2G/B", "Dsus4-D", "|G") & Re-Convert
        std::vector<P::SplitChordToken> splitOut;
        require(P::tryExtractChordsFromToken("Dsus4D", splitOut) &&
                    splitOut.size() == 2 && splitOut[0].chord == "Dsus4" && splitOut[0].colOffset == 0 &&
                    splitOut[1].chord == "D" && splitOut[1].colOffset == 5,
                "Dsus4D splits into Dsus4 (col 0) + D (col 5)");
        require(P::tryExtractChordsFromToken("Gsus4G", splitOut) &&
                    splitOut.size() == 2 && splitOut[0].chord == "Gsus4" && splitOut[1].chord == "G",
                "Gsus4G splits into Gsus4 + G");
        require(P::tryExtractChordsFromToken("C2G/B", splitOut) &&
                    splitOut.size() == 2 && splitOut[0].chord == "C2" && splitOut[1].chord == "G/B",
                "C2G/B splits into C2 + G/B");
        require(P::tryExtractChordsFromToken("G/BC", splitOut) &&
                    splitOut.size() == 2 && splitOut[0].chord == "G/B" && splitOut[1].chord == "C",
                "G/BC splits into G/B + C");
        require(P::tryExtractChordsFromToken("Dsus4-D", splitOut) &&
                    splitOut.size() == 2 && splitOut[0].chord == "Dsus4" && splitOut[1].chord == "D",
                "Dsus4-D hyphenated chords split cleanly");
        require(P::tryExtractChordsFromToken("|G", splitOut) &&
                    splitOut.size() == 1 && splitOut[0].chord == "G" && splitOut[0].colOffset == 1,
                "|G extracts G with barline offset");
        // Safety against ALL-CAPS English words
        require(!P::tryExtractChordsFromToken("FACE", splitOut) &&
                    !P::tryExtractChordsFromToken("DEAD", splitOut) &&
                    !P::tryExtractChordsFromToken("FADE", splitOut) &&
                    !P::tryExtractChordsFromToken("CAFE", splitOut) &&
                    !P::tryExtractChordsFromToken("even-ing", splitOut),
                "ALL-CAPS English words and hyphenated lyrics are NOT split as chords");

        const std::string mixedChart =
            "{title: 10,000 Reasons}\n"
            "{key: G}\n\n"
            "Verse 1:\n"
            "The [C]sun comes [G]up\n"
            "C         G                Dsus4D      G      Gsus4G\n"
            "Let me be singing when the even- ing comes.\n";
        require(P::countUnconvertedChordLines(mixedChart) == 1,
                "detects 1 missed chord-over-lyric line containing Dsus4D and Gsus4G");
        const auto reconv = P::reconvertMissedChordLines(mixedChart);
        require(reconv.convertedLineCount == 1, "reconvertMissedChordLines converted 1 missed line");
        require(reconv.chordProText.find("The [C]sun comes [G]up") != std::string::npos,
                "existing ChordPro lines untouched during re-convert");
        require(reconv.chordProText.find("[Dsus4]") != std::string::npos &&
                    reconv.chordProText.find("[D]") != std::string::npos &&
                    reconv.chordProText.find("[Gsus4]") != std::string::npos &&
                    reconv.chordProText.find("[G]") != std::string::npos,
                "Dsus4D and Gsus4G split and merged inline as separate bracketed chords");
        require(P::countUnconvertedChordLines(reconv.chordProText) == 0,
                "zero unconverted chord lines remain after re-convert");

        // 5. Chord Grid / Bar-Line parsing ({sog}/{eog} + inline | [G] [D/F#] | + Stage Display JSON)
        const std::string gridChart =
            "{title: Grid Song}\n"
            "{key: G}\n\n"
            "{sog: 4x4 Intro}\n"
            "|: G . D/F# . | Em7 . C2 . :| (2x)\n"
            "| G / D / | % ||\n"
            "{eog}\n\n"
            "Verse 1:\n"
            "[G]Regular lyric line\n"
            "Instrumental:\n"
            "| [G]  [D/F#] | [Em7]  [C2] |\n";
        require(P::isChordProFormat(gridChart), "chart with {sog}/{eog} recognized as ChordPro");
        require(P::countUnconvertedChordLines(gridChart) == 0,
                "chords inside {sog}/{eog} are NOT flagged as unconverted lines");

        const auto gridDoc = P::parse(gridChart);
        int gridLineCount = 0;
        for (const auto& ln : gridDoc.lines) {
            if (ln.kind == tracks::ChordProLineKind::ChordGrid) {
                ++gridLineCount;
                require(ln.hasAnyChord(), "ChordGrid line reports hasAnyChord()");
            }
        }
        require(gridLineCount == 3, "parsed 2 {sog} grid lines + 1 inline bar-line chord grid");

        const auto gridSecs = P::extractSections(gridDoc);
        require(gridSecs.size() == 3 && gridSecs[0].header == "Intro" &&
                    P::sectionHasContent(gridSecs[0]),
                "{sog: 4x4 Intro} emitted Intro section header with grid content");
        const auto row0 = P::groupGridTokensIntoMeasures(gridSecs[0].lines[0].gridTokens);
        require(row0.bars.size() == 2 &&
                    row0.bars[0].leftBar == tracks::ChordProGridTokenKind::BarRepeatStart &&
                    row0.bars[1].rightBar == tracks::ChordProGridTokenKind::BarRepeatEnd &&
                    row0.trailingAnnotations.size() == 1 && row0.trailingAnnotations[0] == "(2x)",
                "repeat signs |: ... :| and (2x) annotation grouped cleanly");
        const auto row1 = P::groupGridTokensIntoMeasures(gridSecs[0].lines[1].gridTokens);
        require(row1.bars.size() == 2 &&
                    row1.bars[1].beats.size() == 1 &&
                    row1.bars[1].beats[0].kind == tracks::ChordProGridTokenKind::RepeatBar &&
                    row1.bars[1].rightBar == tracks::ChordProGridTokenKind::BarDouble,
                "repeat-bar % and double barline || parsed cleanly");

        // StageDisplayServer serializes ChordGrid lines into JSON "kind":"grid" with bars + clickScrollSeconds
        require(tracks::StageDisplayServer::parseScrollDurationSeconds("4:00") == 240 &&
                    tracks::StageDisplayServer::parseScrollDurationSeconds("3:30") == 210 &&
                    tracks::StageDisplayServer::parseScrollDurationSeconds("180") == 180 &&
                    tracks::StageDisplayServer::parseScrollDurationSeconds("5") == 15 &&
                    tracks::StageDisplayServer::formatScrollDurationMmSs(210) == "3:30",
                "click-only scroll duration parser & formatter work cleanly");

        tracks::StageDisplayServer gridServer;
        tracks::StageSongSnapshot gSnap;
        gSnap.title = "Grid Song";
        gSnap.key = "G";
        gSnap.clickScrollSeconds = 210;
        gSnap.rawChordProText = gridChart;
        gridServer.publishSongSnapshot(gSnap);
        const std::string gJson = gridServer.buildFullStateJson();
        require(gJson.find("\"kind\":\"grid\"") != std::string::npos &&
                    gJson.find("\"repeat_start\"") != std::string::npos &&
                    gJson.find("\"repeat_end\"") != std::string::npos &&
                    gJson.find("\"double\"") != std::string::npos &&
                    gJson.find("\"clickScrollSeconds\":210") != std::string::npos,
                "StageDisplayServer serializes bar-line chord grids and clickScrollSeconds into JSON");
    }

    auto spans = tracks::buildSectionSpans(secs, false);
    require(spans.size() == 3, "3 section spans built");
    require(spans[0].isPreSong && spans[0].startBar == 0 && spans[0].endBar == 2, "Pre Song span 0..2");
    require(spans[1].isCount && spans[1].startBar == 2 && spans[1].endBar == 3, "Count span 2..3");
    require(!spans[2].isCount && !spans[2].isPreSong && spans[2].startBar == 3 && spans[2].endBar == 7, "Intro span 3..7");

    auto bannerLoop = tracks::computeNowNextBanner(
        spans, true, true, false, 0, 7, 0, -1, false, false, true, false,
        tracks::SongTransitionMode::StayInCurrentSong, false);
    require(bannerLoop.nowLabel == "Pre Song", "banner shows Pre Song");
    require(bannerLoop.nextLabel == "LOOP: Pre Song", "banner shows LOOP: Pre Song when looping");

    // 2. Metronome timing & voice count checks (120 BPM 4/4 @ 44100 Hz -> 88200 samples/bar)
    auto makeImpulse = [](float amp) {
        juce::AudioBuffer<float> b(1, 32);
        b.clear();
        b.setSample(0, 0, amp);
        return b;
    };
    {
        tracks::Metronome met;
        met.prepare(44100.0);
        met.setTempo(120);
        met.setTimeSignature("4/4");
        met.setSections(secs);
        met.setUseSectionCountIn(true);
        met.setClickChannel(0);
        met.setGuideChannel(1);
        met.setClickGain(1.0f);
        met.setGuideGain(1.0f);
        met.loadClickSamples(makeImpulse(0.4f), makeImpulse(0.9f));
        met.loadVoiceWord("one", makeImpulse(0.7f));
        met.loadVoiceWord("two", makeImpulse(0.7f));
        met.loadVoiceWord("three", makeImpulse(0.7f));
        met.loadVoiceWord("four", makeImpulse(0.7f));
        met.loadVoiceWord("intro", makeImpulse(0.8f));

        require(met.hasLeadingPreSongSection(), "metronome recognizes leading Pre Song");
        require(met.getPrependedCountBars() == 0, "no prepended count bars before Pre Song");
        require(met.getAudioGateBar() == 2, "audio gate bar == 2");
        require(met.getAudioOriginBar() == 3, "audio origin bar == 3");

        const int barSamples = static_cast<int>(met.getFramesPerBar());
        require(barSamples == 88200, "44100Hz 120BPM 4/4 bar == 88200 samples");

        // Render 2 bars of Pre Song: click fires, guide voice stays completely silent
        juce::AudioBuffer<float> buf(2, barSamples * 3);
        buf.clear();
        met.renderBlock(buf, 0, barSamples * 3);

        float preSongGuidePeak = buf.getMagnitude(1, 0, barSamples * 2);
        float preSongClickPeak = buf.getMagnitude(0, 0, barSamples * 2);
        require(preSongClickPeak > 0.5f, "click plays during Pre Song");
        require(preSongGuidePeak < 1e-5f, "no count-in guide voice during Pre Song");

        // Bar 2 is the 1-bar manual Count section -> guide voice must fire!
        float countGuidePeak = buf.getMagnitude(1, barSamples * 2, barSamples);
        require(countGuidePeak > 0.5f, "guide count fires during manual Count section after Pre Song");
    }

    std::cout << "[Test] Pre Song Section (Metronome & SectionSpan) verified!" << std::endl;
}


void testTimeSignatureChangesTempoMapMetronomeAndMidi() {
    std::cout << "[Test] Variable Time Signatures (TempoMap, Metronome & MIDI Import)..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("TimeSignatureChanges test failed: ") + msg);
    };

    const double sr = 44100.0;

    // 1. TempoMap: 4/4 base at 120 BPM (88200 frames/bar), drop to 2/4 at Bar 5 (44100 frames/bar), return to 4/4 at Bar 6
    {
        std::vector<tracks::TempoPoint> pts = {
            { std::nullopt, 5, 1.0, 0.0, 0.0, 0, "2/4" },
            { std::nullopt, 6, 1.0, 0.0, 0.0, 1, "4/4" }
        };
        tracks::TempoMap map;
        map.rebuild(sr, 120.0, 1.0, "4/4", /*prependedCountBars=*/2, pts);

        require(map.hasMeterChanges(), "hasMeterChanges() true");
        require(map.hasAnyAutomation(), "hasAnyAutomation() true");
        require(!map.hasTempoAutomation(), "meter-only map hasTempoAutomation() false");

        // Count-in bars (0, 1) and musical bars 1..4 (total bars 2..5) are 4/4 = 88200 frames each
        require(map.getMeterAtBar(0).timeSignature == "4/4", "count-in bar 0 is 4/4");
        require(map.getMeterAtBar(5).timeSignature == "4/4", "musical bar 4 (total bar 5) is 4/4");
        require(map.getMeterAtBar(6).timeSignature == "2/4", "musical bar 5 (total bar 6) is 2/4");
        require(map.getMeterAtBar(7).timeSignature == "4/4", "musical bar 6 (total bar 7) returns to 4/4");

        const int64_t bar5Start = map.barToFrame(6); // 6 bars of 4/4 = 6 * 88200
        const int64_t bar6Start = map.barToFrame(7); // + 1 bar of 2/4 = + 44100
        const int64_t bar7Start = map.barToFrame(8); // + 1 bar of 4/4 = + 88200
        require(std::abs(bar5Start - 6 * 88200) <= 2, "bar 5 starts at 6 * 88200");
        require(std::abs((bar6Start - bar5Start) - 44100) <= 2, "2/4 bar lasts exactly half of 4/4 bar (44100 frames)");
        require(std::abs((bar7Start - bar6Start) - 88200) <= 2, "4/4 bar after 2/4 returns to 88200 frames");

        // Round-trip frameToBarDouble across the 2/4 bar
        const double midTwoFour = map.frameToBarDouble(bar5Start + 22050);
        require(std::abs(midTwoFour - 6.5) < 1e-4, "midpoint of 2/4 bar maps to bar 6.5");
        const double backToFourFour = map.frameToBarDouble(bar6Start + 44100);
        require(std::abs(backToFourFour - 7.5) < 1e-4, "midpoint of subsequent 4/4 bar maps to bar 7.5");
    }

    // 2. TempoMap: 4/4 (120 BPM) -> 6/8 (120 BPM dotted-quarter) at Bar 3, plus tempo ramp crossing meter change
    {
        std::vector<tracks::TempoPoint> pts = {
            { std::nullopt, 2, 1.0, 140.0, 2.0, 0, "" },    // Ramp 120 -> 140 over 2 bars (Bar 2..4), crossing 6/8 at Bar 3
            { std::nullopt, 3, 1.0, 0.0, 0.0, 1, "6/8" }
        };
        tracks::TempoMap map;
        map.rebuild(sr, 120.0, 1.0, "4/4", /*prependedCountBars=*/0, pts);
        require(map.hasMeterChanges() && map.hasTempoAutomation(), "both meter and tempo changes active");
        require(map.getMeterAtBar(1).timeSignature == "4/4", "Bar 2 is 4/4");
        require(map.getMeterAtBar(2).timeSignature == "6/8" && map.getMeterAtBar(2).pulseCountPerBar == 6, "Bar 3 is 6/8 (6 eighth pulses)");
        // At Bar 4 (steady 140 BPM dotted-quarter in 6/8): 2 dotted-quarters/bar -> 2 * (60/140) * 44100 = 37800 frames/bar
        const int64_t b4Start = map.barToFrame(3);
        const int64_t b5Start = map.barToFrame(4);
        const double expected68Bar = 2.0 * (60.0 / 140.0) * sr;
        require(std::abs(static_cast<double>(b5Start - b4Start) - expected68Bar) <= 3.0,
                "steady 6/8 bar at 140 BPM dotted-quarter has exact duration");
        // Verify round-trip frame <-> bar inside the split ramp
        const double probeBar = 2.5;
        const int64_t probeFrame = map.barToFrame(probeBar);
        require(std::abs(map.frameToBarDouble(probeFrame) - probeBar) < 1e-3,
                "frameToBarDouble round-trips cleanly across ramp crossing 4/4 -> 6/8 boundary");
    }

    // 3. Metronome: renders accurate accents/clicks & updates getCurrentTimeSignature() across 4/4 -> 2/4 -> 6/8
    {
        auto makeImpulse = [](float amp) {
            juce::AudioBuffer<float> b(1, 32);
            b.clear();
            b.setSample(0, 0, amp);
            return b;
        };
        tracks::Metronome met;
        met.prepare(sr);
        met.setTempo(120);
        met.setTimeSignature("4/4");
        met.setUseSectionCountIn(true);
        met.setSections({ { std::nullopt, "Count", 2, 0 }, { std::nullopt, "Main", 8, 1 } }); // prependedCountBars = 0
        met.setClickChannel(0);
        met.setGuideChannel(1);
        met.setClickGain(1.0f);
        met.setGuideGain(0.0f);
        met.loadClickSamples(makeImpulse(0.40f), makeImpulse(0.90f));

        std::vector<tracks::TempoPoint> pts = {
            { std::nullopt, 2, 1.0, 0.0, 0.0, 0, "2/4" },
            { std::nullopt, 3, 1.0, 0.0, 0.0, 1, "6/8" }
        };
        met.setTempoMap(120, pts);
        met.reset();
        require(met.hasMeterChanges(), "Metronome reports hasMeterChanges()");
        require(met.getCurrentTimeSignature() == "4/4", "starts in 4/4");

        // Render Bar 1 (4/4 = 88200), Bar 2 (2/4 = 44100), Bar 3 (6/8 @ 120 dotted-quarter = 44100)
        const int totalFrames = 88200 + 44100 + 44100;
        juce::AudioBuffer<float> out(2, totalFrames);
        out.clear();
        std::string sigInBar1, sigInBar2, sigInBar3;
        constexpr int kBlock = 512;
        for (int off = 0; off < totalFrames; off += kBlock) {
            const int n = std::min(kBlock, totalFrames - off);
            met.renderBlock(out, off, n);
            if (off == 1024) sigInBar1 = met.getCurrentTimeSignature();
            if (off >= 88200 + 1024 && sigInBar2.empty()) sigInBar2 = met.getCurrentTimeSignature();
            if (off >= 88200 + 44100 + 1024 && sigInBar3.empty()) sigInBar3 = met.getCurrentTimeSignature();
        }

        require(sigInBar1 == "4/4", "Bar 1 live meter is 4/4");
        require(sigInBar2 == "2/4", "Bar 2 live meter switches to 2/4");
        require(sigInBar3 == "6/8", "Bar 3 live meter switches to 6/8");

        // Verify accent clicks hit exact barlines: sample 0 (Bar 1), sample 88200 (Bar 2 = 2/4), sample 132300 (Bar 3 = 6/8)
        require(std::abs(out.getSample(0, 0) - 0.90f) < 1e-4f, "Bar 1 Beat 1 accent at sample 0");
        require(std::abs(out.getSample(0, 88200) - 0.90f) < 1e-4f, "Bar 2 (2/4) Beat 1 accent at sample 88200");
        require(std::abs(out.getSample(0, 88200 + 22050) - 0.40f) < 1e-4f, "Bar 2 (2/4) Beat 2 normal click at +22050");
        require(std::abs(out.getSample(0, 88200 + 44100) - 0.90f) < 1e-4f, "Bar 3 (6/8) Beat 1 accent at sample 132300");
        // In 6/8 at 120 BPM dotted-quarter, Beat 4 (second dotted-quarter pulse) is at +22050 and plays normal click (0.40)
        require(std::abs(out.getSample(0, 88200 + 44100 + 22050) - 0.40f) < 1e-4f, "Bar 3 (6/8) Beat 4 normal click at +22050");
    }

    // 4. MIDI Tempo & Meter Import: 4/4 @ Bar 1 (120 BPM), 2/4 @ Bar 3, 4/4 @ Bar 4, 140 BPM @ Bar 5
    {
        juce::MidiFile mf;
        const short tpq = 480;
        mf.setTicksPerQuarterNote(tpq);
        juce::MidiMessageSequence seq;
        // Tick 0: 4/4 + 120 BPM (500,000 us/qtr)
        seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(4, 4), 0.0);
        seq.addEvent(juce::MidiMessage::tempoMetaEvent(500000), 0.0);
        // Bar 3 starts after 2 bars of 4/4 = 8 quarters = 3840 ticks -> 2/4
        seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(2, 4), 8.0 * tpq);
        // Bar 4 starts after 1 bar of 2/4 = +2 quarters = 10 quarters -> 4/4
        seq.addEvent(juce::MidiMessage::timeSignatureMetaEvent(4, 4), 10.0 * tpq);
        // Bar 5 starts after 1 bar of 4/4 = +4 quarters = 14 quarters -> 140 BPM
        seq.addEvent(juce::MidiMessage::tempoMetaEvent(static_cast<int>(std::llround(60000000.0 / 140.0))), 14.0 * tpq);
        seq.updateMatchedPairs();
        mf.addTrack(seq);

        auto res = tracks::parseMidiTempoMap(mf, "4/4", 120);
        require(res.success, ("MIDI import succeeded: " + res.message).c_str());
        require(res.detectedBaseTempo.has_value() && *res.detectedBaseTempo == 120, "detected base tempo 120");
        require(res.detectedBaseTimeSignature.has_value() && *res.detectedBaseTimeSignature == "4/4", "detected base meter 4/4");
        require(res.points.size() == 3, "imported 3 points (2/4 @ Bar 3, 4/4 @ Bar 4, 140 BPM @ Bar 5)");
        require(res.points[0].bar == 3 && res.points[0].timeSignature == "2/4" && !res.points[0].hasTempoChange(),
                "point 0 is meter-only 2/4 at Bar 3");
        require(res.points[1].bar == 4 && res.points[1].timeSignature == "4/4" && !res.points[1].hasTempoChange(),
                "point 1 is meter-only 4/4 at Bar 4");
        require(res.points[2].bar == 5 && res.points[2].hasTempoChange() && std::abs(res.points[2].bpm - 140.0) < 0.2,
                "point 2 is 140 BPM at Bar 5 (accurately offset by the 2/4 bar!)");
    }

    std::cout << "[Test] Variable Time Signatures verified!" << std::endl;
}


void testPerSectionClickSubdivisions() {
    std::cout << "[Test] Per-Section Click Subdivisions (Sticky Carry-Forward, Quarter Reset & Live Override)..." << std::endl;
    auto require = [](bool cond, const char* msg) {
        if (!cond) throw std::runtime_error(std::string("PerSectionSubdivisions test failed: ") + msg);
    };

    const double sr = 44100.0; // 120 BPM 4/4 -> 22050 samples/beat, 88200 samples/bar
    constexpr int kBar = 88200;
    auto makeImpulse = [](float amp) {
        juce::AudioBuffer<float> b(1, 32);
        b.clear();
        b.setSample(0, 0, amp);
        return b;
    };

    tracks::Metronome met;
    met.prepare(sr);
    met.setTempo(120);
    met.setTimeSignature("4/4");
    met.setUseSectionCountIn(true);
    met.setClickChannel(0);
    met.setGuideChannel(1);
    met.setClickGain(1.0f);
    met.setEighthClickGain(1.0f);
    met.setSixteenthClickGain(1.0f);
    met.setGuideGain(0.0f);
    // Distinct amplitudes: quarter=0.40, accent=0.90, eighth=0.25, sixteenth=0.12
    met.loadClickSamples(makeImpulse(0.40f), makeImpulse(0.90f), makeImpulse(0.25f), makeImpulse(0.12f));

    // Leading 2-bar Count -> prependedCountBars = 0.
    // Bar 0..1: Count   (Keep -> inherits base tick box = OFF)
    // Bar 2:    Intro   (+8ths -> turns 8ths ON)
    // Bar 3:    Verse 1 (Keep -> CARRIES FORWARD 8ths ON!)
    // Bar 4:    Chorus  (Quarter -> turns 8ths OFF)
    // Bar 5:    Verse 2 (Keep -> CARRIES FORWARD Quarter OFF!)
    // Bar 6:    Bridge  (+16ths -> turns 16ths ON)
    // Bar 7:    Outro   (Keep -> CARRIES FORWARD 16ths ON!)
    std::vector<tracks::SongSection> secs = {
        { std::nullopt, "Count",   2, 0, -1, -1 },
        { std::nullopt, "Intro",   1, 1,  1,  0 },
        { std::nullopt, "Verse 1", 1, 2, -1, -1 },
        { std::nullopt, "Chorus",  1, 3,  0,  0 },
        { std::nullopt, "Verse 2", 1, 4, -1, -1 },
        { std::nullopt, "Bridge",  1, 5,  0,  1 },
        { std::nullopt, "Outro",   1, 6, -1, -1 }
    };
    met.setSections(secs);
    met.setClickSubdivisions(false, false);
    met.reset();
    require(met.hasSectionSubdivisionAutomation(), "Metronome detects per-section subdivision overrides");

    juce::AudioBuffer<float> out(2, kBar * 8);
    out.clear();
    bool eff8Intro = false, eff8Verse1 = false, eff8Chorus = true, eff8Verse2 = true, eff16Bridge = false, eff16Outro = false;
    constexpr int kBlock = 512;
    for (int off = 0; off < kBar * 8; off += kBlock) {
        const int n = std::min(kBlock, kBar * 8 - off);
        met.renderBlock(out, off, n);
        if (off >= kBar * 2 + 1024 && off < kBar * 2 + 2048) eff8Intro = met.getEffectiveEighthsEnabled();
        if (off >= kBar * 3 + 1024 && off < kBar * 3 + 2048) eff8Verse1 = met.getEffectiveEighthsEnabled();
        if (off >= kBar * 4 + 1024 && off < kBar * 4 + 2048) eff8Chorus = met.getEffectiveEighthsEnabled();
        if (off >= kBar * 5 + 1024 && off < kBar * 5 + 2048) eff8Verse2 = met.getEffectiveEighthsEnabled();
        if (off >= kBar * 6 + 1024 && off < kBar * 6 + 2048) eff16Bridge = met.getEffectiveSixteenthsEnabled();
        if (off >= kBar * 7 + 1024 && off < kBar * 7 + 2048) eff16Outro = met.getEffectiveSixteenthsEnabled();
    }

    require(eff8Intro && eff8Verse1 && !eff8Chorus && !eff8Verse2 && eff16Bridge && eff16Outro,
            "Sticky carry-forward: Intro(+8) -> Verse1(8) -> Chorus(Qtr) -> Verse2(Qtr) -> Bridge(+16) -> Outro(16)");

    // Check actual audio impulses at beat-1 '&' (+11025) and 'e' (+5512..5513):
    require(std::abs(out.getSample(0, 11025)) < 1e-5f, "Count bar has no 8th click");
    require(std::abs(out.getSample(0, kBar * 2 + 11025) - 0.25f) < 1e-4f, "Intro bar plays 8th click at '&'");
    require(std::abs(out.getSample(0, kBar * 3 + 11025) - 0.25f) < 1e-4f, "Verse 1 (Keep) carries forward 8th click at '&'");
    require(std::abs(out.getSample(0, kBar * 4 + 11025)) < 1e-5f, "Chorus (Quarter) turns 8ths OFF");
    require(std::abs(out.getSample(0, kBar * 5 + 11025)) < 1e-5f, "Verse 2 (Keep) carries forward Quarter OFF");
    const float bridgeE = std::max(std::abs(out.getSample(0, kBar * 6 + 5512)),
                                   std::abs(out.getSample(0, kBar * 6 + 5513)));
    const float outroE = std::max(std::abs(out.getSample(0, kBar * 7 + 5512)),
                                  std::abs(out.getSample(0, kBar * 7 + 5513)));
    require(std::abs(bridgeE - 0.12f) < 1e-4f, "Bridge bar plays 16th click at 'e'");
    require(std::abs(outroE - 0.12f) < 1e-4f, "Outro (Keep) carries forward 16th click at 'e'");

    // Direct jump straight into Verse 1 (Keep after Intro +8ths) immediately picks up carried-forward 8ths!
    met.reset();
    met.jumpToFrame(kBar * 3);
    require(met.getEffectiveEighthsEnabled() && !met.getEffectiveSixteenthsEnabled(),
            "Direct jump into Verse 1 (Keep) inherits carried-forward 8ths from Intro");

    // Live manual override during Intro (+8ths -> forced OFF live):
    // stays OFF through Verse 1 (Keep), then resumes programmed +16ths at Bridge (explicit change)!
    met.reset();
    met.jumpToFrame(kBar * 2 + 512); // Inside Intro
    require(met.getEffectiveEighthsEnabled(), "Inside Intro starts with 8ths ON");
    met.setClickSubdivisions(false, false, /*liveSectionOverride=*/true);
    require(!met.getEffectiveEighthsEnabled(), "Live manual override turns 8ths OFF immediately inside Intro");
    // Render into Verse 1 (Bar 3, Keep) -> live override stays sticky across Keep section!
    juce::AudioBuffer<float> tmp1(2, kBar);
    tmp1.clear();
    met.renderBlock(tmp1, 0, kBar);
    require(!met.getEffectiveEighthsEnabled() && !met.getEffectiveSixteenthsEnabled(),
            "Live override stays sticky across following Keep section (Verse 1)");
    // Render through Chorus (Quarter) and Verse 2 into Bridge (+16ths) -> explicit change resumes!
    juce::AudioBuffer<float> tmp3(2, kBar * 3);
    tmp3.clear();
    met.renderBlock(tmp3, 0, kBar * 3);
    require(met.getEffectiveSixteenthsEnabled() && !met.getEffectiveEighthsEnabled(),
            "Next explicit programmed change (+16ths at Bridge) cleanly resumes automation");

    // Base tick boxes (8ths ON) apply to start of song and carry through leading Keep sections
    // until an explicit Quarter section turns them off for the rest of the song
    met.setSections({
        { std::nullopt, "Count",     2, 0, -1, -1 },
        { std::nullopt, "Verse 1",   1, 1, -1, -1 },
        { std::nullopt, "Breakdown", 1, 2,  0,  0 },
        { std::nullopt, "Ending",    1, 3, -1, -1 }
    });
    met.setClickSubdivisions(true, false); // Base 8ths ON
    met.reset();
    met.jumpToFrame(kBar * 2); // Verse 1 (Keep) -> still base 8ths ON
    require(met.getEffectiveEighthsEnabled(), "Base 8ths ON applies to initial Keep sections");
    met.jumpToFrame(kBar * 3); // Breakdown (Quarter) -> 8ths OFF
    require(!met.getEffectiveEighthsEnabled(), "Breakdown (Quarter) turns off base 8ths");
    met.jumpToFrame(kBar * 4); // Ending (Keep) -> stays Quarter OFF!
    require(!met.getEffectiveEighthsEnabled(), "Ending (Keep) carries forward Quarter OFF");

    // Muting Click (clickGain == 0) must silence 8ths & 16ths together (both simple & compound meters),
    // while keeping Guide cues unaffected and immediately restoring subdivisions when unmuted
    {
        met.setSections({});
        met.setTimeSignature("4/4");
        met.setClickSubdivisions(true, true);
        met.setEighthClickGain(0.9f);
        met.setSixteenthClickGain(0.8f);
        met.setClickGain(0.0f); // Click muted
        met.reset();
        juce::AudioBuffer<float> mutedBuf(2, kBar);
        mutedBuf.clear();
        met.renderBlock(mutedBuf, 0, kBar);
        require(mutedBuf.getMagnitude(0, 0, kBar) == 0.0f,
                "Muting Click silences main, 8th, and 16th clicks together in 4/4");

        met.setTimeSignature("6/8");
        met.setClickSubdivisions(true, true);
        met.reset();
        mutedBuf.clear();
        met.renderBlock(mutedBuf, 0, kBar);
        require(mutedBuf.getMagnitude(0, 0, kBar) == 0.0f,
                "Muting Click silences main, compound 8th, and 16th clicks together in 6/8");

        met.setClickGain(1.0f); // Click unmuted
        met.reset();
        juce::AudioBuffer<float> unmutedBuf(2, kBar);
        unmutedBuf.clear();
        met.renderBlock(unmutedBuf, 0, kBar);
        require(unmutedBuf.getMagnitude(0, 0, kBar) > 0.1f,
                "Unmuting Click restores main, 8th, and 16th clicks");
    }

    std::cout << "[Test] Per-Section Click Subdivisions verified!" << std::endl;
}


void testSectionDirectionAnnouncementAndCountFit() {
    std::cout << "[Test] Section Direction Announcements & Adaptive Count-In Fit..." << std::endl;
    using namespace tracks;
    auto require = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("SectionDirection test failed: " + msg);
    };

    // 1. Model helpers: direction combines into guideCueKey & spokenCueText without breaking normalizedKey()
    {
        SongSection s;
        s.name = "Chorus";
        s.direction = "  drop down  ";
        require(s.normalizedKey() == "chorus", "normalizedKey() ignores direction for ChordPro matching");
        require(s.trimmedDirection() == "drop down", "trimmedDirection() trims surrounding whitespace");
        require(s.guideCueKey() == "chorus | drop down", "guideCueKey() combines normalized section and direction");
        require(s.spokenCueText() == "Chorus, drop down", "spokenCueText() formats 'Chorus, drop down'");

        SongSection plain;
        plain.name = "Verse 1";
        plain.direction = "   ";
        require(plain.guideCueKey() == "verse 1", "empty direction uses base normalizedKey()");
        require(plain.spokenCueText() == "Verse 1", "empty direction speaks section name only");

        // duplicateSectionAt preserves direction
        std::vector<SongSection> secs = { s };
        const int dupIdx = duplicateSectionAt(secs, 0);
        require(dupIdx == 1 && secs.size() == 2 && secs[1].direction == "  drop down  ",
                "duplicateSectionAt preserves section direction");

        // buildSectionSpans propagates direction and cueKey
        auto spans = buildSectionSpans({ s }, 2);
        require(spans.size() == 1 && spans[0].normalizedKey == "chorus" &&
                    spans[0].direction == "drop down" && spans[0].cueKey == "chorus | drop down",
                "buildSectionSpans populates direction and cueKey");
    }

    // 2. Metronome adaptive count-in fit: plays "Chorus, drop down" on Beat 1, then ONLY count numbers after it finishes
    auto runCueBarCheck = [&](int bpm, int cueDurationSamples, bool expectTwo, bool expectThree, bool expectFour) {
        const double sr = 44100.0;
        Metronome met;
        met.prepare(sr);
        met.setTempo(bpm);
        met.setTimeSignature("4/4");
        met.setClickChannel(0);
        met.setGuideChannel(1);
        met.setClickGain(0.0f);
        met.setGuideGain(1.0f);

        // Build distinct marker buffers for section cue (0.20) and count words "two" (0.40), "three" (0.60), "four" (0.80)
        auto makeMarker = [](int len, float amp) {
            juce::AudioBuffer<float> b(1, std::max(1, len));
            for (int i = 0; i < b.getNumSamples(); ++i) b.setSample(0, i, amp);
            return b;
        };

        met.loadVoiceWord("one", makeMarker(256, 0.10f));
        met.loadVoiceWord("two", makeMarker(256, 0.40f));
        met.loadVoiceWord("three", makeMarker(256, 0.60f));
        met.loadVoiceWord("four", makeMarker(256, 0.80f));
        met.loadSectionCue("chorus | drop down", makeMarker(cueDurationSamples, 0.20f));

        SongSection intro;
        intro.name = "Intro";
        intro.lengthBars = 1;
        SongSection chorus;
        chorus.name = "Chorus";
        chorus.lengthBars = 4;
        chorus.direction = "drop down";

        met.setSections({ intro, chorus });
        met.setUseSectionCountIn(true);
        // Timeline: bars 0..1 = prepended count-in, bar 2 = Intro (cue bar for Chorus!), bar 3..6 = Chorus
        require(met.getScheduledGuideCueForBeat(2, 0) == "section:chorus | drop down",
                "Bar 2 Beat 1 schedules 'section:chorus | drop down'");

        const int64_t bar2Start = met.getFrameForBar(2.0);
        const int64_t bar3Start = met.getFrameForBar(3.0);
        const int barFrames = static_cast<int>(bar3Start - bar2Start);
        const int beatFrames = barFrames / 4;

        met.jumpToFrame(bar2Start);
        juce::AudioBuffer<float> out(2, barFrames);
        out.clear();
        const int block = 256;
        for (int off = 0; off < barFrames; off += block) {
            met.renderBlock(out, off, std::min(block, barFrames - off));
        }

        // Sample 10 frames after each beat start on Guide channel (ch 1)
        const float v1 = out.getSample(1, 10);
        const float v2 = out.getSample(1, beatFrames + 10);
        const float v3 = out.getSample(1, beatFrames * 2 + 10);
        const float v4 = out.getSample(1, beatFrames * 3 + 10);

        require(std::abs(v1 - 0.20f) < 0.02f, "Beat 1 plays the section+direction cue (0.20)");
        if (expectTwo) {
            require(v2 > 0.35f, "Beat 2 plays 'two' when cue finished before Beat 2");
        } else {
            require(v2 < 0.25f, "Beat 2 skips 'two' while section+direction cue is still playing");
        }
        if (expectThree) {
            require(v3 > 0.55f, "Beat 3 plays 'three' when cue finished before Beat 3");
        } else {
            require(v3 < 0.25f, "Beat 3 skips 'three' while section+direction cue is still playing");
        }
        if (expectFour) {
            require(v4 > 0.75f, "Beat 4 plays 'four' when cue finished before Beat 4");
        } else {
            require(v4 < 0.25f, "Beat 4 skips 'four' while section+direction cue is still playing");
        }
    };

    // 1.10s cue at 120 BPM (0.50s/beat): finishes at ~1.135s -> skips 2 & 3, plays 4!
    runCueBarCheck(120, static_cast<int>(44100 * 1.10), false, false, true);
    // 1.10s cue at 75 BPM (0.80s/beat): finishes at ~1.135s -> skips 2, plays 3 & 4!
    runCueBarCheck(75, static_cast<int>(44100 * 1.10), false, true, true);
    // Short 0.35s cue at 120 BPM (0.50s/beat): finishes at ~0.385s -> plays 2, 3, 4!
    runCueBarCheck(120, static_cast<int>(44100 * 0.35), true, true, true);
    // Long 1.85s cue at 120 BPM (2.00s/bar): finishes at ~1.885s -> skips 2, 3, 4!
    runCueBarCheck(120, static_cast<int>(44100 * 1.85), false, false, false);

    // 3. Fallback: if "chorus | drop down" isn't loaded yet, Metronome falls back to base "chorus" buffer
    {
        Metronome met;
        met.prepare(44100.0);
        met.setTempo(120);
        met.setTimeSignature("4/4");
        met.setClickChannel(0);
        met.setGuideChannel(1);
        met.setClickGain(0.0f);
        met.setGuideGain(1.0f);

        juce::AudioBuffer<float> baseChorus(1, 4410); // 0.1s
        for (int i = 0; i < baseChorus.getNumSamples(); ++i) baseChorus.setSample(0, i, 0.33f);
        met.loadSectionCue("chorus", baseChorus);

        SongSection intro; intro.name = "Intro"; intro.lengthBars = 1;
        SongSection chorus; chorus.name = "Chorus"; chorus.lengthBars = 4; chorus.direction = "drop down";
        met.setSections({ intro, chorus });
        met.setUseSectionCountIn(true);

        met.jumpToFrame(met.getFrameForBar(2.0));
        juce::AudioBuffer<float> out(2, 512);
        out.clear();
        met.renderBlock(out, 0, 512);
        require(std::abs(out.getSample(1, 10) - 0.33f) < 0.02f,
                "Falls back cleanly to base 'chorus' cue while custom direction WAV is synthesizing");
    }

    std::cout << "[Test] Section Direction Announcements & Adaptive Count-In Fit verified!" << std::endl;
}


void testSoftLimiterTransparencyCeilingAndIsolation() {
    std::cout << "[Test] SoftLimiter Transparency, Brickwall Ceiling, Release & Channel Isolation..." << std::endl;
    using namespace tracks;
    auto require = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("SoftLimiter test failed: " + msg);
    };

    SoftLimiter lim;
    lim.prepare(44100.0);

    // 1. Strictly transparent below threshold (0.85)
    {
        std::vector<float> orig(1024), buf(1024);
        for (int i = 0; i < 1024; ++i) {
            orig[static_cast<size_t>(i)] = 0.75f * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 44100.0);
            buf[static_cast<size_t>(i)] = orig[static_cast<size_t>(i)];
        }
        lim.processChannel(0, buf.data(), 1024);
        for (int i = 0; i < 1024; ++i) {
            require(buf[static_cast<size_t>(i)] == orig[static_cast<size_t>(i)],
                    "Signals <= 0.85 pass through bit-transparently");
        }
        require(lim.getLastGainReduction(0) == 1.0f, "No gain reduction for nominal signals");
    }

    // 2. Extreme overload (+18 dB = 8.0 peak) stays strictly below ceiling (0.96) without flat-top hard clipping
    {
        lim.reset();
        std::vector<float> buf(2048);
        for (int i = 0; i < 2048; ++i) {
            buf[static_cast<size_t>(i)] = 8.0f * std::sin(2.0 * 3.141592653589793 * 220.0 * i / 44100.0);
        }
        lim.processChannel(1, buf.data(), 2048);
        float peak = 0.0f;
        for (float s : buf) {
            require(std::isfinite(s), "Limited output is always finite");
            peak = std::max(peak, std::abs(s));
        }
        require(peak <= SoftLimiter::kCeiling && peak > SoftLimiter::kThreshold,
                "Overloaded output stays cleanly between threshold (0.85) and ceiling (0.96)");
        require(lim.getLastGainReduction(1) < 0.25f, "Envelope gain reduction engages on sustained hot overload");
    }

    // 3. Per-channel isolation: hot overload on Ch 1 never ducks Ch 0
    {
        std::vector<float> ch0(512, 0.60f);
        lim.processChannel(0, ch0.data(), 512);
        for (float s : ch0) {
            require(s == 0.60f, "Hot overload on Ch 1 does not affect Ch 0");
        }
    }

    // 4. Smooth release recovery after hot burst
    {
        std::vector<float> quiet(44100 / 2, 0.40f); // 500 ms nominal tail on Ch 1
        lim.processChannel(1, quiet.data(), static_cast<int>(quiet.size()));
        require(std::abs(quiet.back() - 0.40f) < 1e-4f,
                "Limiter releases smoothly back to unity gain after hot burst");
    }

    // 5. NaN / Inf sanitization without poisoning state
    {
        lim.reset();
        float bad[4] = { std::numeric_limits<float>::quiet_NaN(),
                         std::numeric_limits<float>::infinity(),
                         -std::numeric_limits<float>::infinity(),
                         0.50f };
        lim.processChannel(2, bad, 4);
        require(bad[0] == 0.0f && bad[1] == 0.0f && bad[2] == 0.0f && bad[3] == 0.50f,
                "NaN/Inf samples sanitized safely to 0.0 without corrupting subsequent samples");
    }

    std::cout << "[Test] SoftLimiter verified!" << std::endl;
}


void testAmbientPadSynthKeyCrossfadeAndEnvelopes() {
    using namespace tracks;
    std::cout << "[Test] AmbientPadSynth: Key Register, Envelopes, Crossfade & Presets..." << std::endl;
    auto require = [](bool cond, const std::string& msg) {
        if (!cond) throw std::runtime_error("AmbientPadSynth test failed: " + msg);
    };

    AmbientPadSynth synth;
    synth.reset(44100.0);
    synth.setFadeSeconds(0.25f); // fast fade for crisp test runtime
    synth.setGain(0.8f);
    synth.setTone(0.5f);

    // 1. Silent when disabled
    {
        std::vector<float> bufL(512, 0.0f), bufR(512, 0.0f);
        require(!synth.renderAdd(bufL.data(), bufR.data(), 512), "Disabled pad renders nothing");
        require(!synth.isAudible(), "Disabled pad is not audible");
    }

    // 2. Register folding keeps every key in F2 (41) .. E3 (52) and parses Major/Minor keys
    for (int pc = 0; pc < 12; ++pc) {
        const int midi = AmbientPadSynth::pitchClassToRootMidiNote(pc);
        require(midi >= 41 && midi <= 52, "Every pitch class folds cleanly into F2..E3 register");
    }
    require(synth.setKey("G") && synth.getPitchClass() == 7 && synth.getKeyName() == "G", "Parse G major");
    require(synth.setKey("F#m") && synth.getPitchClass() == 6 && synth.getKeyName() == "F#", "Parse F# minor");
    require(synth.setKey("Eb") && synth.getPitchClass() == 3 && synth.getKeyName() == "Eb", "Parse Eb major");

    // 3. Smooth swell-in with stereo width and zero clicks/NaNs
    synth.setKey("C");
    synth.setEnabled(true);
    {
        const int total = 44100 / 2; // 0.5s
        std::vector<float> bufL(static_cast<size_t>(total), 0.0f);
        std::vector<float> bufR(static_cast<size_t>(total), 0.0f);
        require(synth.renderAdd(bufL.data(), bufR.data(), total), "Enabled pad renders audio");
        require(synth.isAudible(), "Enabled pad reports audible");

        float maxAbs = 0.0f;
        float maxStep = 0.0f;
        float stereoDiff = 0.0f;
        for (int i = 0; i < total; ++i) {
            require(std::isfinite(bufL[static_cast<size_t>(i)]) && std::isfinite(bufR[static_cast<size_t>(i)]),
                    "Pad samples are finite");
            maxAbs = std::max(maxAbs, std::max(std::abs(bufL[static_cast<size_t>(i)]), std::abs(bufR[static_cast<size_t>(i)])));
            stereoDiff = std::max(stereoDiff, std::abs(bufL[static_cast<size_t>(i)] - bufR[static_cast<size_t>(i)]));
            if (i > 0) {
                maxStep = std::max(maxStep, std::abs(bufL[static_cast<size_t>(i)] - bufL[static_cast<size_t>(i - 1)]));
            }
        }
        require(maxAbs > 0.05f && maxAbs < 0.75f, "Pad sits in warm headroom range");
        require(stereoDiff > 0.01f, "Detuned stereo oscillators produce genuine stereo width");
        require(maxStep < 0.06f, "Swell-in is smooth without click transients");
    }

    // 4. Smooth equal-power crossfade between keys (C -> G) across presets
    const AmbientPadPreset presets[3] = { AmbientPadPreset::Warm, AmbientPadPreset::Shimmer, AmbientPadPreset::Deep };
    for (int pIdx = 0; pIdx < 3; ++pIdx) {
        synth.setPreset(presets[pIdx]);
        synth.setKey(pIdx % 2 == 0 ? "G" : "D");
        const int total = 44100 / 2;
        std::vector<float> bufL(static_cast<size_t>(total), 0.0f);
        std::vector<float> bufR(static_cast<size_t>(total), 0.0f);
        require(synth.renderAdd(bufL.data(), bufR.data(), total), "Key crossfade renders smoothly");
        float maxStep = 0.0f;
        float rmsMid = 0.0f;
        for (int i = 1; i < total; ++i) {
            maxStep = std::max(maxStep, std::abs(bufL[static_cast<size_t>(i)] - bufL[static_cast<size_t>(i - 1)]));
            if (i >= total / 4 && i < total / 2) {
                rmsMid += bufL[static_cast<size_t>(i)] * bufL[static_cast<size_t>(i)];
            }
        }
        require(maxStep < 0.08f, "Key/preset crossfade has no abrupt click discontinuity");
        require(std::sqrt(rmsMid / static_cast<float>(total / 4)) > 0.02f, "Equal-power crossfade stays warm through midpoint");
    }

    // 5. Smooth fade-out back to silence
    synth.setEnabled(false);
    {
        const int total = 44100 / 2; // > 0.25s fade
        std::vector<float> bufL(static_cast<size_t>(total), 0.0f);
        std::vector<float> bufR(static_cast<size_t>(total), 0.0f);
        synth.renderAdd(bufL.data(), bufR.data(), total);
        require(!synth.isAudible(), "Pad settles cleanly to silent after fade-out completes");
        require(std::abs(bufL.back()) < 1e-5f && std::abs(bufR.back()) < 1e-5f, "Tail reaches exact silence");
    }

    // 6. Custom Audio Pad sample looping & crossfade seam continuity
    {
        auto sampleBuf = std::make_shared<AmbientPadSampleBuffer>();
        sampleBuf->sampleRate = 44100.0;
        const int totalFrames = 44100; // 1.0s
        sampleBuf->left.resize(static_cast<size_t>(totalFrames));
        sampleBuf->right.resize(static_cast<size_t>(totalFrames));
        for (int i = 0; i < totalFrames; ++i) {
            const double t = static_cast<double>(i) / 44100.0;
            sampleBuf->left[static_cast<size_t>(i)]  = 0.30f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 130.81 * t));
            sampleBuf->right[static_cast<size_t>(i)] = 0.30f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 196.00 * t));
        }
        sampleBuf->loopStart = 4410;
        sampleBuf->loopXfadeLen = 11025;

        synth.reset(44100.0);
        synth.setFadeSeconds(0.25f);
        synth.setGain(0.8f);
        synth.setTone(1.0f); // Transparent bypass at Bright
        synth.setCustomSampleBuffer(sampleBuf);
        synth.setEnabled(true);

        // Render 2.2 seconds (crosses the loop boundary twice) and verify smooth continuity
        const int renderLen = 44100 * 2 + 8820;
        std::vector<float> outL(static_cast<size_t>(renderLen), 0.0f);
        std::vector<float> outR(static_cast<size_t>(renderLen), 0.0f);
        require(synth.renderAdd(outL.data(), outR.data(), renderLen), "Custom sample pad renders continuously");

        float maxStep = 0.0f;
        float loopRegionPeak = 0.0f;
        for (int i = 1; i < renderLen; ++i) {
            maxStep = std::max(maxStep, std::abs(outL[static_cast<size_t>(i)] - outL[static_cast<size_t>(i - 1)]));
            if (i > 44100) {
                loopRegionPeak = std::max(loopRegionPeak, std::abs(outL[static_cast<size_t>(i)]));
            }
        }
        require(loopRegionPeak > 0.08f, "Looped custom sample sustains steadily past buffer end");
        require(maxStep < 0.06f, "Loop crossfade seam has zero click discontinuity");
    }

    // 7. PadPackService filename key detection, single-file & multi-key folder import, and nearest-key resolution
    {
        auto det = [](const std::string& f) { return PadPackService::detectPitchClassFromFilename(f); };
        require(det("C.wav") == 0, "Detect C.wav");
        require(det("Warm Pad - Eb.mp3") == 3, "Detect Warm Pad - Eb.mp3");
        require(det("Spitfire_Strings_F#m.flac") == 6, "Detect Spitfire_Strings_F#m.flac");
        require(det("01 - A Warm Pad - G.wav") == 7, "Detect last key token G (ignoring lowercase 'a')");
        require(det("Shimmer_B_flat.m4a") == 10, "Detect two-token B_flat");
        require(det("Ambient_Pad_Drone.wav") == std::nullopt, "Do not false-match 'Ambient' as key A");

        namespace fs = std::filesystem;
        const fs::path tmpRoot = fs::temp_directory_path() / "mdinabox_padpack_service_test";
        std::error_code ec;
        fs::remove_all(tmpRoot, ec);
        fs::create_directories(tmpRoot / "src_folder", ec);
        fs::create_directories(tmpRoot / "managed_pads", ec);

        auto writeSineWav = [](const fs::path& dest, double freqHz, double sr = 44100.0, double secs = 0.5) {
            juce::WavAudioFormat wavFmt;
            juce::File f(dest.string());
            f.deleteFile();
            std::unique_ptr<juce::FileOutputStream> fos(f.createOutputStream());
            if (!fos || !fos->openedOk()) throw std::runtime_error("open wav");
            std::unique_ptr<juce::AudioFormatWriter> w(wavFmt.createWriterFor(fos.get(), sr, 2, 16, {}, 0));
            if (!w) throw std::runtime_error("writer");
            fos.release();
            const int n = static_cast<int>(sr * secs);
            juce::AudioBuffer<float> b(2, n);
            for (int i = 0; i < n; ++i) {
                float v = 0.35f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * freqHz * i / sr));
                b.setSample(0, i, v);
                b.setSample(1, i, v);
            }
            w->writeFromAudioSampleBuffer(b, 0, n);
        };

        writeSineWav(tmpRoot / "src_folder" / "Spitfire_Strings_C.wav", 130.81);
        writeSineWav(tmpRoot / "src_folder" / "Spitfire_Strings_G.wav", 196.00);
        writeSineWav(tmpRoot / "single_spitfire.wav", 146.83); // D

        PadPackService::setPadPacksRootOverride(tmpRoot / "managed_pads");

        std::string err;
        auto folderPack = PadPackService::importPadFolder(tmpRoot / "src_folder", "Spitfire Strings", &err);
        require(folderPack.has_value() && folderPack->nativeKeyCount() == 2,
                "Folder import detected 2 native keys (C & G)");
        auto [fC, sC] = folderPack->resolveFileAndSemitoneShift(0);
        auto [fG, sG] = folderPack->resolveFileAndSemitoneShift(7);
        auto [fA, sA] = folderPack->resolveFileAndSemitoneShift(9);
        require(!fC.empty() && sC == 0, "Native C resolves with 0 semitone shift");
        require(!fG.empty() && sG == 0, "Native G resolves with 0 semitone shift");
        require(fA == fG && sA == 2, "Missing A resolves from nearest native G (+2 semitones)");

        auto singlePack = PadPackService::importSinglePadFile(tmpRoot / "single_spitfire.wav", "LABS Frozen", 2, &err);
        require(singlePack.has_value() && singlePack->nativeKeyCount() == 1,
                "Single-file import succeeds with 1 base key (D)");
        auto [fE, sE] = singlePack->resolveFileAndSemitoneShift(4);
        require(!fE.empty() && sE == 2, "Single-file pack resolves E from D (+2 semitones)");

        require(PadPackService::listCustomPadPacks().size() == 2, "Both imported packs listed");
        require(PadPackService::deleteCustomPadPack(singlePack->id, &err), "Delete custom pad pack succeeds");
        require(PadPackService::listCustomPadPacks().size() == 1, "Deleted pack removed from listing");

        PadPackService::setPadPacksRootOverride({});
        fs::remove_all(tmpRoot, ec);
    }

    std::cout << "[Test] AmbientPadSynth verified!" << std::endl;
}

