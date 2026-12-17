#include <JuceHeader.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <tuple>
#include <vector>

#include "machines/GranularFxMachine.h"

namespace
{
constexpr double kPi2 = 6.28318530717958647692;

void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAILED: " << message << '\n'; std::exit(1); }
}
}

int main()
{
    GranularFxMachine chop;
    chop.prepareToPlay(1000.0, 10);
    chop.setSecondsPerTick(0.01);
    auto controls = chop.getControlBoxes({});
    require(controls.size() == 6 && controls[0].size() == 16, "CHOP publishes a fixed complete logical grid");
    auto visual = chop.getUIBoxes({});
    require(visual.size() == 8 && visual[0].size() == 17,
            "CHOP editor is one 8x17 sectioned performance page");
    require(visual[0][0].text == "CAPTURE / MONITOR" && visual[0][3].text == "PLAYBACK"
            && visual[0][6].text == "CHOP / COUNT" && visual[0][9].text == "GRAIN BEHAVIOUR",
            "CHOP page carries the four section headers");
    require(visual[0][0].isDisabled && visual[2][3].isDisabled,
            "CHOP section headers are display-only");
    require(visual[3][2].text == "RESET" && static_cast<bool>(visual[3][2].onActivate)
            && visual[1][5].text == "RETRIG" && static_cast<bool>(visual[1][5].onActivate)
            && visual[5][8].text == "NEXT" && static_cast<bool>(visual[5][8].onActivate)
            && visual[7][8].text == "TRIG" && static_cast<bool>(visual[7][8].onActivate),
            "CHOP page exposes the RESET/RETRIG/NEXT/TRIG action cells");
    require(!chop.cycleUiPanel(1) && !chop.cycleUiPanel(-1), "CHOP page cycling is removed");
    visual = chop.getUIBoxes({});
    require(visual.size() == 8 && visual[0].size() == 17, "CHOP page layout stays fixed");
    require(controls[0][10].text == "THRU" && controls[1][10].text == "THRU" && !controls[1][10].isDisabled,
            "THRU occupies the retired MIX coordinate in the logical grid");
    bool logicalKeysStable = true;
    for (const auto& column : controls) for (const auto& cell : column)
        if (!cell.focusKey.empty() && cell.focusKey.rfind("grid-", 0) != 0) logicalKeysStable = false;
    require(logicalKeysStable, "logical grid keeps grid-* focus keys for MCP/Focus");
    require(visual[3][2].focusKey.rfind("visual-action-", 0) == 0,
            "RESET is a visual-only action with no MCP identity");
    controls[1][1].onInsert(1.0); // one quarter = eight ticks
    controls[1][2].onInsert(1.0); // every tick qualifies
    controls[1][0].onInsert(1.0); // idempotent capture request
    controls[1][0].onInsert(1.0);

    long tick = 1;
    for (int block = 0; block < 9; ++block)
    {
        ModulationClockTick boundary { 0, tick++ };
        MachineBlockTimingView timing { &boundary, 1, 10, false, true, block == 0, false, false };
        chop.setBlockTiming(&timing);
        juce::AudioBuffer<float> audio(1, 10);
        for (int sample = 0; sample < 10; ++sample) audio.setSample(0, sample, 0.5f);
        chop.processAudioBuffer(audio);
    }
    require(chop.getCaptureState() == GranularFxMachine::CaptureState::ready,
            "capture ends on the exact qualifying end boundary");
    GranularFxMachine::UiBankView bankA, bankB;
    chop.getUiBankView(0, bankA); chop.getUiBankView(1, bankB);
    require((bankA.valid || bankB.valid) && (bankA.regionCount > 0 || bankB.regionCount > 0),
            "live panel publishes completed bank waveform and chop regions");
    std::array<int, GranularFxMachine::kUiVoiceGroups> groups {};
    chop.getUiVoiceGroups(groups);
    int groupTotal = 0; for (const auto count : groups) groupTotal += count;
    require(groupTotal == chop.getActiveVoiceCount(), "live panel grouped voice occupancy matches active count");

    controls = chop.getControlBoxes({});
    controls[1][3].onInsert(1.0);
    juce::AudioBuffer<float> playback(1, 32); playback.clear();
    chop.processAudioBuffer(playback);
    float peak = 0.0f;
    for (int sample = 0; sample < playback.getNumSamples(); ++sample) peak = std::max(peak, std::abs(playback.getSample(0, sample)));
    require(peak > 0.01f, "captured audio plays while current stack input is silent");

    juce::MemoryBlock state; chop.getStateInformation(state);
    GranularFxMachine restored; restored.prepareToPlay(1000.0, 10);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    require(restored.getCaptureState() == GranularFxMachine::CaptureState::empty,
            "machine state restores parameters without persisting captured audio");
    const unsigned char invalid[] { 0xff, 0xfe };
    restored.setStateInformation(invalid, static_cast<int>(sizeof(invalid)));

    // Dry passes at unity whenever playback is inactive or empty, with the
    // default THRU on: a freshly inserted CHOP slot must not mute its stack.
    {
        GranularFxMachine pass;
        pass.prepareToPlay(1000.0, 10);
        pass.setSecondsPerTick(0.01);
        juce::AudioBuffer<float> dry(1, 10);
        for (int sample = 0; sample < 10; ++sample) dry.setSample(0, sample, 0.25f);
        pass.processAudioBuffer(dry);
        require(std::abs(dry.getSample(0, 5) - 0.25f) < 1e-6f, "dry passes at unity when playback is empty");
        auto passGrid = pass.getControlBoxes({});
        passGrid[1][1].onInsert(1.0);
        passGrid[1][2].onInsert(1.0);
        passGrid[1][0].onInsert(1.0);
        long passTick = 1;
        for (int block = 0; block < 3; ++block)
        {
            ModulationClockTick boundary { 0, passTick++ };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, block == 0, false, false };
            pass.setBlockTiming(&timing);
            dry.clear();
            for (int sample = 0; sample < 10; ++sample) dry.setSample(0, sample, 0.25f);
            pass.processAudioBuffer(dry);
        }
        require(pass.getCaptureState() == GranularFxMachine::CaptureState::recording,
                "capture is still recording during the dry pass-through check");
        require(std::abs(dry.getSample(0, 5) - 0.25f) < 1e-6f, "dry passes at unity while recording (PLAY off)");
    }

    // DENS SYNC/FREE and LEN REL/ABS mode toggles persist through state.
    {
        GranularFxMachine tuned;
        tuned.prepareToPlay(1000.0, 10);
        auto tunedGrid = tuned.getControlBoxes({});
        tunedGrid[3][2].onInsert(0.0);
        tunedGrid[3][4].onInsert(0.0);
        juce::MemoryBlock tunedState;
        tuned.getStateInformation(tunedState);
        GranularFxMachine tunedRestored;
        tunedRestored.prepareToPlay(1000.0, 10);
        tunedRestored.setStateInformation(tunedState.getData(), static_cast<int>(tunedState.getSize()));
        const auto restoredGrid = tunedRestored.getControlBoxes({});
        require(std::abs(restoredGrid[3][2].valueNorm) < 1e-6f && std::abs(restoredGrid[3][4].valueNorm) < 1e-6f,
                "DENS/LEN mode toggles persist through machine state");
    }

    // OLA-coherent normalisation: constant source, STRCH, Hann, GLEN = 2 hops
    // (50% overlap) must hold steady-state DC at unity within 0.5 dB.
    {
        GranularFxMachine ola;
        ola.prepareToPlay(1000.0, 10);
        ola.setSecondsPerTick(0.01);
        auto olaGrid = ola.getControlBoxes({});
        olaGrid[1][2].onInsert(1.0); // QNT every tick
        olaGrid[1][0].onInsert(1.0); // REC
        for (long t = 1; t <= 33; ++t)
        {
            ModulationClockTick boundary { 0, t };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            ola.setBlockTiming(&timing);
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 1.0f);
            ola.processAudioBuffer(block);
        }
        require(ola.getCaptureState() == GranularFxMachine::CaptureState::ready, "OLA capture ready");
        auto olaPlay = ola.getControlBoxes({});
        olaPlay[1][6].onInsert(1.0); // MODE STRCH
        olaPlay[3][3].onInsert(2.0); // GLEN = 2 hops (50% overlap)
        olaPlay[1][3].onInsert(1.0); // PLAY
        juce::AudioBuffer<float> silent(1, 6000); silent.clear();
        ola.processAudioBuffer(silent); // no clock: immediate start
        // Measure the steady state only: the 10 ms playback fade-in ramps the
        // loop up from the (silent) capture phase before it.
        double dc = 0.0;
        for (int s = 4000; s < 5999; ++s) dc += silent.getSample(0, s);
        dc /= 1999.0;
        require(std::abs(dc - 1.0) < 0.006, "STRCH Hann OLA keeps constant DC within 0.5 dB");
    }

    // Beat-locked tape: the same recorded tick span traverses in output time
    // set by the current tempo, including a live tempo change mid-playback.
    {
        GranularFxMachine tape;
        tape.prepareToPlay(1000.0, 10);
        tape.setSecondsPerTick(0.01);
        auto tapeGrid = tape.getControlBoxes({});
        tapeGrid[1][1].onInsert(1.0); // RLEN one beat = eight ticks
        tapeGrid[1][2].onInsert(1.0); // QNT every tick
        // CHOP=2 leaves the raw home loop (CHOP=1/TAPE/LIN/SPD=1/FINE=1) so
        // the tick-locked tape path is exercised; HOLD keeps one region in
        // place so the progress wraps smoothly instead of jumping per region.
        tapeGrid[1][4].onInsert(2.0); // CHOP two regions of four ticks
        tapeGrid[1][5].onInsert(4.0); // SEL HOLD
        tapeGrid[1][0].onInsert(1.0); // REC
        for (long t = 1; t <= 9; ++t)
        {
            ModulationClockTick boundary { 0, t };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            tape.setBlockTiming(&timing);
            juce::AudioBuffer<float> block(1, 10);
            const float value = static_cast<float>(t - 1) / 8.0f;
            for (int s = 0; s < 10; ++s) block.setSample(0, s, value);
            tape.processAudioBuffer(block);
        }
        require(tape.getCaptureState() == GranularFxMachine::CaptureState::ready, "beat-lock capture ready");
        tape.getControlBoxes({})[1][3].onInsert(1.0); // PLAY (TAPE)
        juce::AudioBuffer<float> warm(1, 300); warm.clear();
        tape.processAudioBuffer(warm);
        const auto step = [&tape]
        {
            ModulationClockTick boundary { 0, 1 };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            tape.setBlockTiming(&timing);
            juce::AudioBuffer<float> block(1, 10); block.clear();
            tape.processAudioBuffer(block);
        };
        // Each step() is a 10-sample block; ticksPerSample is the expected
        // virtual source-tick advance per sample at the current tempo, and
        // regionTicks is the selected region length in source ticks (four,
        // since progress wraps within the held region).
        const auto advance = [&tape, &step](int blocks, double ticksPerSample, double regionTicks)
        {
            const double start = tape.getPlaybackProgress();
            for (int b = 0; b < blocks; ++b) step();
            const double expected = std::fmod(start + static_cast<double>(blocks) * 10.0 * ticksPerSample / regionTicks, 1.0);
            const double actual = tape.getPlaybackProgress();
            return std::abs(std::abs(actual - expected) - 1.0) < 0.01 || std::abs(actual - expected) < 0.01;
        };
        require(advance(53, 0.1, 4.0), "TAPE traverses at current tempo (0.01 s/tick)");
        tape.setSecondsPerTick(0.02); // half tempo, no recapture
        require(advance(53, 0.05, 4.0), "TAPE re-locks to the new tempo live");
    }

    // Start semantics (clean-loop rework): PLAY begins on the audio thread
    // without waiting for another clock boundary. Pressed before or during a
    // capture it stays silent until the capture completes, then starts at the
    // capture end boundary itself; from stopped with a valid bank it starts at
    // the very next callback even with no clock at all.
    {
        GranularFxMachine qnt;
        qnt.prepareToPlay(1000.0, 10);
        qnt.setSecondsPerTick(0.01);
        auto qntGrid = qnt.getControlBoxes({});
        qntGrid[1][1].onInsert(1.0); // RLEN one beat = eight ticks
        // QNT stays at the default eight ticks.
        qntGrid[1][0].onInsert(1.0); // REC
        qntGrid[1][3].onInsert(1.0); // PLAY before capture
        bool startedEarly = false;
        for (long t = 1; t <= 9; ++t)
        {
            ModulationClockTick boundary { 0, t };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            qnt.setBlockTiming(&timing);
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.5f);
            qnt.processAudioBuffer(block);
            if (t < 9 && qnt.getPlaybackState() == GranularFxMachine::PlaybackState::playing)
                startedEarly = true;
        }
        require(!startedEarly, "PLAY before capture does not start during the capture");
        require(qnt.getCaptureState() == GranularFxMachine::CaptureState::ready, "capture still completes");
        require(qnt.getPlaybackState() == GranularFxMachine::PlaybackState::playing,
                "PLAY before capture starts on the capture end boundary");
    }
    {
        GranularFxMachine immediate;
        immediate.prepareToPlay(1000.0, 10);
        immediate.setSecondsPerTick(0.01);
        auto immediateGrid = immediate.getControlBoxes({});
        immediateGrid[1][1].onInsert(1.0); // RLEN one beat = eight ticks
        immediateGrid[1][2].onInsert(1.0); // QNT every tick
        immediateGrid[1][0].onInsert(1.0); // REC
        for (long t = 1; t <= 9; ++t)
        {
            ModulationClockTick boundary { 0, t };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            immediate.setBlockTiming(&timing);
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.25f);
            immediate.processAudioBuffer(block);
        }
        require(immediate.getPlaybackState() == GranularFxMachine::PlaybackState::off,
                "machine is stopped before the PLAY request");
        immediateGrid[1][3].onInsert(1.0); // PLAY
        juce::AudioBuffer<float> block(1, 10); block.clear();
        immediate.processAudioBuffer(block); // no clock at all
        require(immediate.getPlaybackState() == GranularFxMachine::PlaybackState::playing,
                "PLAY starts at the next callback without a clock");
    }

    // --- Clean-loop rework (2026-11-26) ---
    // Transparent home loop: at the home configuration TAPE plays the
    // captured samples raw and in order, wraps after exactly the recorded
    // sample count, and the wrap is a hard discontinuity with no seam
    // smoothing. Verified sample-exact at 44.1/48/96 kHz, two block sizes.
    {
        const double rates[] { 44100.0, 48000.0, 96000.0 };
        const int blockSizes[] { 64, 512 };
        for (double rate : rates)
        {
            for (int blockSize : blockSizes)
            {
                GranularFxMachine m;
                m.prepareToPlay(rate, blockSize);
                m.setSecondsPerTick(60.0 / 120.0 / 8.0); // 120 BPM
                auto grid = m.getControlBoxes({});
                grid[1][1].onInsert(1.0); // RLEN one beat = eight ticks
                grid[1][2].onInsert(1.0); // QNT every tick
                grid[1][0].onInsert(1.0); // REC
                grid[1][10].onInsert(0.0); // THRU off: the output is the loop alone
                grid[1][3].onInsert(1.0);  // PLAY: starts when the capture completes
                const int samplesPerTick = static_cast<int>(std::lround(rate * 0.00625));
                const std::size_t length = static_cast<std::size_t>(8 * samplesPerTick);
                const auto pattern = [&](std::size_t index)
                {
                    return (index < length / 2) ? 0.25f : -0.25f;
                };
                std::vector<float> output;
                const std::size_t totalSamples = 3 * length + 2 * static_cast<std::size_t>(blockSize);
                output.reserve(totalSamples);
                for (std::size_t blockStart = 0; blockStart < totalSamples; blockStart += static_cast<std::size_t>(blockSize))
                {
                    const int numSamples = static_cast<int>(juce::jmin(static_cast<std::size_t>(blockSize), totalSamples - blockStart));
                    std::vector<ModulationClockTick> ticks;
                    for (int tickIndex = 1; tickIndex <= 9; ++tickIndex)
                    {
                        const int offset = (tickIndex - 1) * samplesPerTick - static_cast<int>(blockStart);
                        if (offset >= 0 && offset < numSamples)
                            ticks.push_back({ offset, tickIndex });
                    }
                    MachineBlockTimingView timing { ticks.empty() ? nullptr : &ticks[0], ticks.size(),
                                                    numSamples, false, true, false, false, false };
                    m.setBlockTiming(&timing);
                    juce::AudioBuffer<float> block(1, numSamples);
                    for (int s = 0; s < numSamples; ++s)
                    {
                        const std::size_t absolute = blockStart + static_cast<std::size_t>(s);
                        block.setSample(0, s, absolute < length ? pattern(absolute) : 0.0f);
                    }
                    m.processAudioBuffer(block);
                    for (int s = 0; s < numSamples; ++s) output.push_back(block.getSample(0, s));
                }
                require(m.getCaptureState() == GranularFxMachine::CaptureState::ready, "neutral loop capture ready");
                require(m.getPlaybackState() == GranularFxMachine::PlaybackState::playing,
                        "neutral loop starts on the capture end boundary");
                float maxDelta = 0.0f;
                for (std::size_t sample = length; sample < output.size(); ++sample)
                    maxDelta = std::max(maxDelta, std::abs(output[sample] - pattern(sample % length)));
                require(maxDelta < 1e-6f, "home TAPE loop is sample-exact with a raw wrap (44.1/48/96 kHz)");
            }
        }
    }

    // THRU is an independent unity input monitor: recording taps the input
    // before THRU, captured playback is always unity, and THRU only decides
    // whether live input is summed in as well.
    {
        const auto captureConstant = [](GranularFxMachine& machine, bool thru)
        {
            machine.prepareToPlay(1000.0, 10);
            machine.setSecondsPerTick(0.01);
            auto grid = machine.getControlBoxes({});
            if (!thru) grid[1][10].onInsert(0.0); // THRU off
            grid[1][1].onInsert(1.0); grid[1][2].onInsert(1.0);
            grid[1][0].onInsert(1.0); // REC
            for (long t = 1; t <= 9; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
                machine.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, 10);
                for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.5f);
                machine.processAudioBuffer(block);
            }
            require(machine.getCaptureState() == GranularFxMachine::CaptureState::ready, "THRU capture ready");
        };
        {
            GranularFxMachine silent;
            silent.prepareToPlay(1000.0, 10);
            silent.getControlBoxes({})[1][10].onInsert(0.0); // THRU off
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.3f);
            silent.processAudioBuffer(block);
            float silentPeak = 0.0f;
            for (int s = 0; s < 10; ++s) silentPeak = std::max(silentPeak, std::abs(block.getSample(0, s)));
            require(silentPeak <= 0.0f, "stopped with THRU off outputs silence");
        }
        {
            GranularFxMachine loopOnly; captureConstant(loopOnly, true);
            auto grid = loopOnly.getControlBoxes({});
            grid[1][10].onInsert(0.0); // THRU off
            grid[1][3].onInsert(1.0);  // PLAY (immediate, no clock)
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.25f);
            loopOnly.processAudioBuffer(block);
            float delta = 0.0f;
            for (int s = 0; s < 10; ++s) delta = std::max(delta, std::abs(block.getSample(0, s) - 0.5f));
            require(delta < 1e-6f, "playing with THRU off outputs the captured loop alone at unity");
        }
        {
            GranularFxMachine summed; captureConstant(summed, true);
            summed.getControlBoxes({})[1][3].onInsert(1.0); // PLAY, THRU stays on
            juce::AudioBuffer<float> block(1, 10);
            for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.25f);
            summed.processAudioBuffer(block);
            float delta = 0.0f;
            for (int s = 0; s < 10; ++s) delta = std::max(delta, std::abs(block.getSample(0, s) - 0.75f));
            require(delta < 1e-6f, "playing with THRU on sums live input and loop at unity");
        }
        {
            GranularFxMachine isolated; captureConstant(isolated, false); // recorded with THRU off
            isolated.getControlBoxes({})[1][3].onInsert(1.0); // PLAY
            juce::AudioBuffer<float> block(1, 10); block.clear();
            isolated.processAudioBuffer(block);
            float delta = 0.0f;
            for (int s = 0; s < 10; ++s) delta = std::max(delta, std::abs(block.getSample(0, s) - 0.5f));
            require(delta < 1e-6f, "capture listens before THRU (identical content with THRU off)");
        }
    }

    // RESET is a semantic return to the transparent loop: it keeps both
    // completed banks and RLEN/QNT, restores the home values, turns THRU off,
    // clears granular activity and restarts the loop at sample zero.
    {
        // Seven-step ramp pattern (period 7, discontinuous at a 160-sample
        // wrap) so sample-exact playback proves the retrigger point.
        const auto capturePattern = [](GranularFxMachine& machine)
        {
            machine.prepareToPlay(1000.0, 10);
            machine.setSecondsPerTick(0.01);
            auto grid = machine.getControlBoxes({});
            grid[1][1].onInsert(2.0); // RLEN two beats = sixteen ticks (kept by RESET)
            grid[1][2].onInsert(3.0); // QNT every third tick (kept by RESET)
            grid[1][0].onInsert(1.0); // REC
            for (long t = 1; t <= 17; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
                machine.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, 10);
                for (int s = 0; s < 10; ++s)
                    block.setSample(0, s, static_cast<float>((t * 10 + s) % 7) / 7.0f - 0.5f);
                machine.processAudioBuffer(block);
            }
            require(machine.getCaptureState() == GranularFxMachine::CaptureState::ready, "RESET capture ready");
        };
        // The bank holds 160 samples (sixteen ticks); the raw home loop wraps
        // at the bank length, not at the pattern's own period.
        const int bankLength = 160;
        const auto patternAt = [](int index)
        {
            return static_cast<float>((index + 10) % 7) / 7.0f - 0.5f;
        };
        {
            GranularFxMachine m; capturePattern(m);
            auto grid = m.getControlBoxes({});
            grid[1][4].onInsert(16.0);  // CHOP: perturbed
            grid[1][7].onInsert(2.0);   // SPD: perturbed
            grid[1][8].onInsert(1.5);   // FINE: perturbed
            grid[1][13].onInsert(0.5);  // HARM: perturbed
            grid[1][3].onInsert(1.0);   // PLAY (immediate, no clock)
            juce::AudioBuffer<float> run(1, 100); run.clear();
            m.processAudioBuffer(run);  // moves the head away from sample zero
            m.getUIBoxes({})[3][2].onActivate(); // RESET
            juce::AudioBuffer<float> after(1, 400);
            for (int s = 0; s < 400; ++s) after.setSample(0, s, 0.25f); // THRU must be off: no +0.25
            m.processAudioBuffer(after);
            const auto restoredPerturbed = m.getControlBoxes({});
            require(restoredPerturbed[1][4].text == "1", "RESET restores CHOP to the home value");
            require(restoredPerturbed[1][10].text == "OFF", "RESET turns THRU off to isolate the loop");
            require(restoredPerturbed[1][1].text == "2" && restoredPerturbed[1][2].text == "3", "RESET keeps RLEN and QNT");
            require(m.getPlaybackState() == GranularFxMachine::PlaybackState::playing,
                    "RESET starts playback immediately");
            float maxDelta = 0.0f;
            for (int s = 0; s < 400; ++s)
                maxDelta = std::max(maxDelta, std::abs(after.getSample(0, s) - patternAt(s % bankLength)));
            require(maxDelta < 1e-6f, "RESET retriggers the home loop at sample zero");
        }
        {
            GranularFxMachine empty;
            empty.prepareToPlay(1000.0, 10);
            auto grid = empty.getControlBoxes({});
            grid[1][4].onInsert(32.0);  // CHOP: perturbed
            grid[1][7].onInsert(-2.0);  // SPD: perturbed
            grid[1][10].onInsert(1.0);  // THRU: perturbed on
            empty.getUIBoxes({})[3][2].onActivate(); // RESET with no completed bank
            juce::AudioBuffer<float> block(1, 10); block.clear();
            empty.processAudioBuffer(block);
            const auto restoredEmpty = empty.getControlBoxes({});
            require(restoredEmpty[1][4].text == "1" && restoredEmpty[1][7].text == "1.00",
                    "RESET without a bank restores the home values");
            require(restoredEmpty[1][10].text == "OFF", "RESET without a bank turns THRU off");
            require(empty.getPlaybackState() == GranularFxMachine::PlaybackState::off,
                    "RESET without a bank stays stopped");
        }
        {
            GranularFxMachine m; capturePattern(m); // bank A completed
            auto grid = m.getControlBoxes({});
            grid[1][3].onInsert(1.0); // PLAY (immediate)
            juce::AudioBuffer<float> warm(1, 20); warm.clear();
            m.processAudioBuffer(warm);
            grid[1][0].onInsert(1.0); // REC: a second generation on the next tick
            for (long t = 18; t <= 20; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
                m.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, 10);
                for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.9f);
                m.processAudioBuffer(block);
            }
            require(m.getCaptureState() == GranularFxMachine::CaptureState::recording,
                    "second capture is in flight");
            m.getUIBoxes({})[3][2].onActivate(); // RESET: cancel the second generation
            juce::AudioBuffer<float> after(1, 200); after.clear();
            m.processAudioBuffer(after);
            require(m.getCaptureState() == GranularFxMachine::CaptureState::ready,
                    "RESET cancels the incomplete capture");
            float maxDelta = 0.0f;
            for (int s = 0; s < 200; ++s)
                maxDelta = std::max(maxDelta, std::abs(after.getSample(0, s) - patternAt(s % bankLength)));
            require(maxDelta < 1e-6f, "RESET mid-capture replays the previous bank from sample zero");
        }
        {
            // REC stays QNT-aligned: requested between boundaries it arms and
            // waits for the next qualifying tick; RESET while armed cancels it.
            GranularFxMachine armed;
            armed.prepareToPlay(1000.0, 10);
            armed.setSecondsPerTick(0.01);
            auto grid = armed.getControlBoxes({});
            grid[1][2].onInsert(16.0); // QNT sixteen: next qualifying tick after 2 is 17
            for (long t = 1; t <= 2; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
                armed.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, 10);
                for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.5f);
                armed.processAudioBuffer(block);
            }
            grid[1][0].onInsert(1.0); // REC after tick 2
            for (long t = 3; t <= 4; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
                armed.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, 10);
                for (int s = 0; s < 10; ++s) block.setSample(0, s, 0.5f);
                armed.processAudioBuffer(block);
                require(armed.getCaptureState() == GranularFxMachine::CaptureState::armed,
                        "capture stays armed before the QNT boundary");
            }
            armed.getUIBoxes({})[3][2].onActivate(); // RESET while armed
            juce::AudioBuffer<float> block(1, 10); block.clear();
            armed.processAudioBuffer(block);
            require(armed.getCaptureState() == GranularFxMachine::CaptureState::empty,
                    "RESET cancels an armed capture");
            require(armed.getPlaybackState() == GranularFxMachine::PlaybackState::off,
                    "RESET while armed stays stopped");
        }
    }

    // State v2: THRU persists; v1 blobs (no `thru`, legacy `mix`) load with
    // THRU on and the obsolete mix value discarded.
    {
        GranularFxMachine v2;
        v2.prepareToPlay(1000.0, 10);
        v2.getControlBoxes({})[1][10].onInsert(0.0); // THRU off
        juce::MemoryBlock v2State;
        v2.getStateInformation(v2State);
        GranularFxMachine v2Restored;
        v2Restored.prepareToPlay(1000.0, 10);
        v2Restored.setStateInformation(v2State.getData(), static_cast<int>(v2State.getSize()));
        require(v2Restored.getControlBoxes({})[1][10].text == "OFF",
                "THRU survives a v2 state round trip");

        juce::DynamicObject::Ptr legacy = new juce::DynamicObject();
        legacy->setProperty("version", 1);
        legacy->setProperty("rlen", 4); legacy->setProperty("qnt", 8);
        legacy->setProperty("play", 0); legacy->setProperty("chop", 1);
        legacy->setProperty("selection", 0); legacy->setProperty("mode", 0);
        legacy->setProperty("speed", 1.0); legacy->setProperty("fine", 1.0);
        legacy->setProperty("freeze", 0); legacy->setProperty("mix", 0.5); // obsolete
        legacy->setProperty("start", 0.0); legacy->setProperty("end", 1.0);
        legacy->setProperty("position", 0.0); legacy->setProperty("pitch", 0.0);
        legacy->setProperty("density", 8.0); legacy->setProperty("densmode", 1);
        legacy->setProperty("gcount", 1); legacy->setProperty("glen", 1.25);
        legacy->setProperty("lenmode", 1); legacy->setProperty("gms", 80.0);
        legacy->setProperty("spread", 0.0); legacy->setProperty("jitter", 0.0);
        legacy->setProperty("detune", 0.0); legacy->setProperty("window", 1);
        legacy->setProperty("smear", 0.0); legacy->setProperty("shimmer", 0.0);
        legacy->setProperty("harmony", 0.0); legacy->setProperty("scatter", 0.0);
        legacy->setProperty("flow", 0.0); legacy->setProperty("hmode", 0);
        legacy->setProperty("rest", 0); legacy->setProperty("strict", 0);
        legacy->setProperty("seed", 1);
        const juce::String legacyJson = juce::JSON::toString(juce::var(legacy.get()));
        GranularFxMachine migrated;
        migrated.prepareToPlay(1000.0, 10);
        migrated.setStateInformation(legacyJson.toRawUTF8(), legacyJson.getNumBytesAsUTF8());
        const auto migratedGrid = migrated.getControlBoxes({});
        require(migratedGrid[1][10].text == "THRU",
                "v1 blob without `thru` loads with THRU on (mix discarded)");
        require(migratedGrid[1][1].text == "4" && migratedGrid[1][4].text == "1",
                "v1 blob loads current-layout values");
    }

    // --- Symbolic harmony selection (spec 5.2/5.3) ---
    // One 10-sample block per tick (1000 Hz, 0.01 s/tick). Captures
    // `regions` chords of one beat each, then holds the target chord while
    // chop boundaries run. Returns {selected candidate, latched region
    // transposition, fallback status, transpose snapshot}.
    const auto harmonyScenario = [](int regions, const int* chords, int notesPerChord,
                                    const int* target, int targetNotes,
                                    int modeValue, int harmonyModeValue,
                                    float harm, int selectionValue, int strict)
        -> std::tuple<int, int, int, int>
    {
        GranularFxMachine m;
        m.prepareToPlay(1000.0, 10);
        m.setSecondsPerTick(0.01);
        auto grid = m.getControlBoxes({});
        grid[1][1].onInsert(static_cast<double>(regions)); // RLEN: one beat per region
        grid[1][2].onInsert(1.0); // QNT every tick
        grid[1][4].onInsert(static_cast<double>(regions)); // CHOP
        grid[1][5].onInsert(static_cast<double>(selectionValue)); // SEL
        grid[1][6].onInsert(static_cast<double>(modeValue)); // MODE
        grid[5][0].onInsert(static_cast<double>(harmonyModeValue)); // HMODE
        grid[1][13].onInsert(harm); // HARM
        if (strict != 0) grid[5][7].onInsert(1.0); // STRICT
        grid[1][0].onInsert(1.0); // REC
        grid[1][3].onInsert(1.0); // PLAY (queued until capture finishes)
        const int lastBlock = regions * 8; // eight ticks per beat
        for (int block = 0; block <= lastBlock; ++block)
        {
            std::vector<ObservedStackNote> notes;
            const auto push = [&notes](int note, ObservedNoteKind kind)
            {
                ObservedStackNote n;
                n.note = static_cast<unsigned short>(note);
                n.kind = kind;
                notes.push_back(n);
            };
            if (block == 0)
            {
                for (int i = 0; i < notesPerChord; ++i) push(chords[i], ObservedNoteKind::noteOn);
            }
            else if (block < lastBlock && block % 8 == 0)
            {
                const int from = (block / 8 - 1) * notesPerChord, to = (block / 8) * notesPerChord;
                for (int i = 0; i < notesPerChord; ++i) push(chords[from + i], ObservedNoteKind::noteOff);
                for (int i = 0; i < notesPerChord; ++i) push(chords[to + i], ObservedNoteKind::noteOn);
            }
            else if (block == lastBlock)
            {
                for (int i = 0; i < notesPerChord; ++i) push(chords[(regions - 1) * notesPerChord + i], ObservedNoteKind::noteOff);
                for (int i = 0; i < targetNotes; ++i) push(target[i], ObservedNoteKind::noteOn);
            }
            const long captureTick = static_cast<long>(block) + 1;
            ModulationClockTick boundary { 0, captureTick };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            m.setBlockTiming(&timing);
            if (!notes.empty()) m.scheduleObservedNotes(notes);
            juce::AudioBuffer<float> audio(1, 10);
            audio.clear();
            m.processAudioBuffer(audio);
        }
        require(m.getCaptureState() == GranularFxMachine::CaptureState::ready,
                "harmony scenario capture ready");
        // Converge the ~20 ms macro smoothing, then run chop boundaries so
        // the selection policy can latch a region.
        juce::AudioBuffer<float> quiet(1, 10);
        for (int i = 0; i < 500; ++i) { quiet.clear(); m.processAudioBuffer(quiet); }
        for (int block = 0; block < 32; ++block)
        {
            const long phaseTick = static_cast<long>(lastBlock + block + 2);
            ModulationClockTick boundary { 0, phaseTick };
            MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
            m.setBlockTiming(&timing);
            quiet.clear();
            m.processAudioBuffer(quiet);
        }
        return { m.getSelectedCandidate(), m.getSelectedRegionTranspose(),
                 m.getFallbackStatus(), m.getTransposeSnapshot() };
    };

    // Spec 5.3 example: captured C major / A minor / F major / G major,
    // target A minor. MATCH latches the A-minor region untransposed; TRANS
    // must still prefer the existing minor region (a major triad cannot be
    // shifted into a minor one); HARM zero leaves everything untouched.
    {
        const int chords4[12] { 60, 64, 67, 57, 60, 64, 65, 69, 72, 67, 71, 74 };
        const int amTarget[3] { 57, 60, 64 };
        const auto match = harmonyScenario(4, chords4, 3, amTarget, 3, 0, 4, 1.0f, 4, 0);
        require(std::get<0>(match) == 1 && std::get<1>(match) == 0 && std::get<2>(match) == 0,
                "MATCH latches the A-minor region for an A-minor target, untransposed");
        const auto trans = harmonyScenario(4, chords4, 3, amTarget, 3, 0, 5, 1.0f, 4, 0);
        require(std::get<0>(trans) == 1 && std::get<1>(trans) == 0 && std::get<2>(trans) == 0,
                "TRANS prefers the existing minor region over transposing a major triad");
        const auto off = harmonyScenario(4, chords4, 3, amTarget, 3, 0, 4, 0.0f, 4, 0);
        require(std::get<0>(off) == 0 && std::get<1>(off) == 0,
                "HARM zero leaves selection and transposition untouched");
    }

    // Subsets of the target chord are valid (no foreign notes); strict mode
    // rejects a region carrying a foreign pitch class and exposes the status.
    {
        const int amTarget[3] { 57, 60, 64 };
        const int dyad[2] { 60, 64 }; // C+E: a subset of A minor
        const int cMajor[3] { 60, 64, 67 };
        const auto subset = harmonyScenario(1, dyad, 2, amTarget, 3, 0, 4, 1.0f, 4, 0);
        require(std::get<2>(subset) == 0 && std::get<1>(subset) == 0,
                "a subset of the target chord is a valid untransposed MATCH region");
        const auto strict = harmonyScenario(1, cMajor, 3, amTarget, 3, 0, 4, 1.0f, 4, 1);
        require(std::get<2>(strict) != 0 && std::get<1>(strict) == 0,
                "strict mode rejects the foreign-pitch region and exposes fallback");
    }

    // FOLLOW: a single captured C against a single held A takes the -3
    // semitone shift (nearest pitch class), latched per grain birth.
    {
        const int singleC[1] { 60 };
        const int singleA[1] { 57 };
        const auto follow = harmonyScenario(1, singleC, 1, singleA, 1, 1, 3, 1.0f, 0, 0);
        require(std::get<3>(follow) == -3, "FOLLOW shifts a single C to a single A by -3 semitones");
    }

    // Macros are non-destructive effective transforms: base DENS/SMEAR/SHIM
    // values survive a state round trip unchanged (spec 6.1).
    {
        GranularFxMachine macro;
        macro.prepareToPlay(1000.0, 10);
        auto macroGrid = macro.getControlBoxes({});
        macroGrid[3][0].onInsert(5.0); // DENS
        macroGrid[1][11].onInsert(0.8); // SMEAR
        macroGrid[1][12].onInsert(0.5); // SHIM
        // Rebuild: cell valueNorm is a snapshot taken at grid construction.
        const auto after = macro.getControlBoxes({});
        const float densNorm = after[3][0].valueNorm, smearNorm = after[1][11].valueNorm, shimNorm = after[1][12].valueNorm;
        juce::MemoryBlock macroState; macro.getStateInformation(macroState);
        GranularFxMachine macroRestored; macroRestored.prepareToPlay(1000.0, 10);
        macroRestored.setStateInformation(macroState.getData(), static_cast<int>(macroState.getSize()));
        const auto restoredMacro = macroRestored.getControlBoxes({});
        require(std::abs(restoredMacro[3][0].valueNorm - densNorm) < 1e-6f
                && std::abs(restoredMacro[1][11].valueNorm - smearNorm) < 1e-6f
                && std::abs(restoredMacro[1][12].valueNorm - shimNorm) < 1e-6f,
                "macro bases are non-destructive through machine state");
    }

    // Pitch/time (spec 12): a 440 Hz capture stays at 440 Hz under STRCH at
    // half and double speed (grain read rate follows PIT only; SPD stretches
    // the scan), while TAPE at half speed traverses the material half as fast
    // and plays it at 220 Hz.
    {
        const double pitchRate = 8000.0;
        const int pitchBlock = 80; // 10 ms at 8 kHz: one tick per block
        auto captureTone = [&](GranularFxMachine& machine)
        {
            machine.prepareToPlay(pitchRate, pitchBlock);
            machine.setSecondsPerTick(0.01);
            auto grid = machine.getControlBoxes({});
            grid[1][1].onInsert(5.0); // RLEN five beats = 40 ticks = 176 cycles: seamless loop
            grid[1][2].onInsert(1.0); // QNT every tick
            grid[1][4].onInsert(1.0); // CHOP one region (whole capture)
            grid[1][0].onInsert(1.0); // REC
            for (long t = 1; t <= 41; ++t)
            {
                ModulationClockTick boundary { 0, t };
                MachineBlockTimingView timing { &boundary, 1, pitchBlock, false, true, false, false, false };
                machine.setBlockTiming(&timing);
                juce::AudioBuffer<float> block(1, pitchBlock);
                for (int s = 0; s < pitchBlock; ++s)
                    block.setSample(0, s, 0.5f * static_cast<float>(std::sin(kPi2 * 440.0 * (t * pitchBlock + s - pitchBlock) / pitchRate)));
                machine.processAudioBuffer(block);
            }
            require(machine.getCaptureState() == GranularFxMachine::CaptureState::ready, "pitch test capture ready");
        };
        // Play into silence without a clock (immediate start), then identify
        // the dominant frequency of the settled tail via a 4096-point DFT
        // (1.95 Hz/bin at 8 kHz; bins 32..640 cover 62..1250 Hz).
        auto measure = [&](GranularFxMachine& machine, double speed, double expectedHz)
        {
            auto grid = machine.getControlBoxes({});
            grid[1][7].onInsert(speed); // SPD
            grid[1][3].onInsert(1.0);   // PLAY
            std::vector<float> output;
            output.reserve(12800);
            for (int block = 0; block < 160; ++block)
            {
                juce::AudioBuffer<float> silent(1, pitchBlock);
                silent.clear();
                machine.processAudioBuffer(silent);
                for (int s = 0; s < pitchBlock; ++s) output.push_back(silent.getSample(0, s));
            }
            const int tail = static_cast<int>(output.size()) - 4096;
            double dominant = -1.0, bestMagnitude = 0.0;
            for (int bin = 32; bin < 640; ++bin)
            {
                double re = 0.0, im = 0.0;
                for (int i = 0; i < 4096; ++i)
                {
                    const double angle = kPi2 * bin * i / 4096.0;
                    re += output[static_cast<std::size_t>(tail + i)] * std::cos(angle);
                    im -= output[static_cast<std::size_t>(tail + i)] * std::sin(angle);
                }
                const double magnitude = std::sqrt(re * re + im * im);
                if (magnitude > bestMagnitude)
                {
                    bestMagnitude = magnitude;
                    dominant = pitchRate * bin / 4096.0;
                }
            }
            require(bestMagnitude > 0.02, "pitch test output is audible");
            require(std::abs(dominant - expectedHz) < 3.0,
                    ("expected " + juce::String(expectedHz) + " Hz at SPD " + juce::String(speed)
                     + ", measured " + juce::String(dominant)).toRawUTF8());
        };
        GranularFxMachine tapeHalf;
        captureTone(tapeHalf);
        measure(tapeHalf, 0.5, 220.0); // TAPE is the default mode
        GranularFxMachine stretchHalf, stretchDouble;
        captureTone(stretchHalf);
        captureTone(stretchDouble);
        // STRCH: four hops of overlap keeps the amplitude envelope continuous,
        // so the DFT sees the carrier rather than the inter-grain AM sidebands.
        for (GranularFxMachine* stretch : { &stretchHalf, &stretchDouble })
        {
            auto grid = stretch->getControlBoxes({});
            grid[1][6].onInsert(1.0); // MODE STRCH
            grid[3][3].onInsert(4.0); // LEN = 4 hops
        }
        measure(stretchHalf, 0.5, 440.0);
        measure(stretchDouble, 2.0, 440.0);
    }

    // Determinism (spec 12): the same clock/note event stream at block sizes
    // 64/128/256/512 yields the same capture, selection decisions and audio.
    {
        const double sampleRate = 48000.0;
        const double secondsPerTick = 60.0 / 120.0 / 8.0; // 120 BPM
        const int totalSamples = static_cast<int>(sampleRate * 1.5);
        const int blockSizeSet[] { 64, 128, 256, 512 };
        std::vector<std::vector<float>> outputs;
        std::vector<int> selections;
        for (int blockSize : blockSizeSet)
        {
            GranularFxMachine m;
            m.prepareToPlay(sampleRate, blockSize);
            m.setSecondsPerTick(secondsPerTick);
            auto grid = m.getControlBoxes({});
            grid[1][1].onInsert(1.0); // RLEN one beat = eight ticks
            grid[1][2].onInsert(2.0); // QNT every second tick
            grid[1][4].onInsert(2.0); // CHOP two regions
            grid[1][6].onInsert(1.0); // MODE STRCH
            grid[1][5].onInsert(1.0); // SEL RAND
            grid[1][8].onInsert(1.5); // FINE
            grid[3][0].onInsert(20.0); // DENS 20 Hz
            grid[3][2].onInsert(0.0); // DENS FREE
            grid[3][5].onInsert(100.0); // GMS 100 ms
            grid[3][4].onInsert(0.0); // LEN ABS
            grid[1][12].onInsert(0.3f); // SHIM
            grid[1][15].onInsert(0.5f); // FLOW
            grid[1][0].onInsert(1.0); // REC
            grid[1][3].onInsert(1.0); // PLAY
            const long tickStep = static_cast<long>(sampleRate * secondsPerTick); // 1200
            std::vector<float> output;
            output.reserve(totalSamples);
            const int noteOnSample = static_cast<int>(sampleRate * 0.5);
            const int noteOffSample = static_cast<int>(sampleRate * 1.0);
            for (int blockStart = 0; blockStart < totalSamples; blockStart += blockSize)
            {
                const int numSamples = juce::jmin(blockSize, totalSamples - blockStart);
                std::vector<ModulationClockTick> ticks;
                for (long tickSample = 0; tickSample < totalSamples; tickSample += tickStep)
                {
                    const long offset = tickSample - static_cast<long>(blockStart);
                    if (offset >= 0 && offset < numSamples)
                        ticks.push_back({ static_cast<int>(offset), tickSample / tickStep });
                }
                std::vector<ObservedStackNote> notes;
                if (noteOnSample >= blockStart && noteOnSample < blockStart + numSamples)
                {
                    ObservedStackNote n;
                    n.note = 69;
                    n.kind = ObservedNoteKind::noteOn;
                    n.sampleOffset = noteOnSample - blockStart;
                    notes.push_back(n);
                }
                if (noteOffSample >= blockStart && noteOffSample < blockStart + numSamples)
                {
                    ObservedStackNote n;
                    n.note = 69;
                    n.kind = ObservedNoteKind::noteOff;
                    n.sampleOffset = noteOffSample - blockStart;
                    notes.push_back(n);
                }
                MachineBlockTimingView timing { ticks.empty() ? nullptr : &ticks[0], ticks.size(),
                                               numSamples, false, true, false, false, false };
                m.setBlockTiming(&timing);
                if (!notes.empty()) m.scheduleObservedNotes(notes);
                juce::AudioBuffer<float> block(1, numSamples);
                for (int s = 0; s < numSamples; ++s)
                    block.setSample(0, s, 0.25f * std::sin(2.0 * kPi2 * 440.0 * (blockStart + s) / sampleRate));
                m.processAudioBuffer(block);
                for (int s = 0; s < numSamples; ++s) output.push_back(block.getSample(0, s));
            }
            require(m.getCaptureState() == GranularFxMachine::CaptureState::ready, "determinism capture ready");
            outputs.push_back(std::move(output));
            selections.push_back(m.getSelectedCandidate());
        }
        require(selections[0] == selections[1] && selections[1] == selections[2] && selections[2] == selections[3],
                "selection decisions are block-size independent");
        for (std::size_t run = 1; run < outputs.size(); ++run)
        {
            float maxDelta = 0.0f;
            for (std::size_t sample = 0; sample < outputs[run].size(); ++sample)
                maxDelta = std::max(maxDelta, std::abs(outputs[run][sample] - outputs[0][sample]));
            require(maxDelta < 1e-5f, "audio is block-size independent (64/128/256/512)");
        }
    }
    return 0;
}
