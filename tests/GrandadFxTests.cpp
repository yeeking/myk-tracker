#include <JuceHeader.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

#include "machines/GrandadFxMachine.h"

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAILED: " << message << '\n'; std::exit(1); }
}

void processTick(GrandadFxMachine& machine, long tick, float signal, juce::AudioBuffer<float>* result = nullptr)
{
    ModulationClockTick boundary { 0, tick };
    MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
    machine.setBlockTiming(&timing);
    juce::AudioBuffer<float> buffer(1, 10);
    for (int sample = 0; sample < 10; ++sample) buffer.setSample(0, sample, signal);
    machine.processAudioBuffer(buffer);
    if (result != nullptr) result->makeCopyOf(buffer);
}

void processTickWithPulse(GrandadFxMachine& machine, long tick, int pulseSample)
{
    ModulationClockTick boundary { 0, tick };
    MachineBlockTimingView timing { &boundary, 1, 10, false, true, false, false, false };
    machine.setBlockTiming(&timing);
    juce::AudioBuffer<float> buffer(1, 10);
    buffer.clear();
    if (pulseSample >= 0 && pulseSample < buffer.getNumSamples()) buffer.setSample(0, pulseSample, 1.0f);
    machine.processAudioBuffer(buffer);
}

void captureOneBar(GrandadFxMachine& machine, float signal)
{
    auto controls = machine.getControlBoxes({});
    controls[1][1].onInsert(1.0); // CAPLEN
    controls[1][0].onInsert(1.0); // REC
    for (long tick = 1; tick <= 65; ++tick) processTick(machine, tick, signal);
    require(machine.getCaptureState() == GrandadFxMachine::CaptureState::ready, "one-bar capture commits on its end boundary");
}

void verifyExactNeutralReplay(int grainCount)
{
    GrandadFxMachine machine;
    machine.prepareToPlay(1000.0, 10);
    machine.setSecondsPerTick(0.01);
    machine.setProcessingEnabled(true);
    auto controls = machine.getControlBoxes({});
    controls[1][1].onInsert(1.0);
    controls[1][0].onInsert(1.0);
    // A different DC value for every capture tick makes accidental source
    // reordering, gaps, or resampling immediately observable.
    for (long tick = 1; tick <= 65; ++tick)
    {
        const float input = tick >= 33 && tick < 65 ? static_cast<float>(tick) / 100.0f : 0.0f;
        processTick(machine, tick, input);
    }
    require(machine.getCaptureState() == GrandadFxMachine::CaptureState::ready, "tagged capture completes before neutral replay");
    controls = machine.getControlBoxes({});
    controls[1][3].onInsert(0.0); // THRU off: output must be only the buffer.
    controls[3][1].onInsert(grainCount);
    controls[1][4].onInsert(1.0);
    for (long tick = 66; tick < 97; ++tick) processTick(machine, tick, 0.0f);
    for (long tick = 97; tick < 129; ++tick)
    {
        juce::AudioBuffer<float> rendered;
        processTick(machine, tick, 0.0f, &rendered);
        const float expected = static_cast<float>(tick - 64) / 100.0f;
        for (int sample = 0; sample < rendered.getNumSamples(); ++sample)
            require(std::abs(rendered.getSample(0, sample) - expected) < 1.0e-6f,
                    "neutral GRANDAD playback exactly reconstructs each recorded rhythmic section");
    }
}

void verifyMeasuredBeatAlignment()
{
    GrandadFxMachine machine;
    machine.prepareToPlay(1000.0, 10);
    machine.setSecondsPerTick(0.01);
    machine.setProcessingEnabled(true);
    auto controls = machine.getControlBoxes({});
    controls[1][1].onInsert(1.0);
    controls[1][0].onInsert(1.0);
    for (long tick = 1; tick <= 65; ++tick)
    {
        // Three attacks appear two samples before their beat lines.  The
        // capture analyser sees each one on the following beat observation.
        const int pulse = tick == 40 || tick == 48 || tick == 56 ? 8 : -1;
        processTickWithPulse(machine, tick, pulse);
    }
    GrandadFxMachine::UiView view; machine.getUiView(view);
    require(view.beatCount == 5, "one captured bar publishes its four beat divisions");
    require(view.alignmentOffsetSamples == -2, "consistent early attacks produce a negative beat-grid alignment");
    require(std::abs(view.beatPositions[1] - (0.25f - 2.0f / 320.0f)) < 1.0e-6f,
            "the displayed beat line moves to the measured early attack position");
}

void verifyGateKeepsSourceSpeed()
{
    GrandadFxMachine machine;
    machine.prepareToPlay(1000.0, 10);
    machine.setSecondsPerTick(0.01);
    machine.setProcessingEnabled(true);
    auto controls = machine.getControlBoxes({});
    controls[1][1].onInsert(1.0);
    controls[1][0].onInsert(1.0);
    for (long tick = 1; tick <= 65; ++tick)
    {
        const float input = tick >= 33 && tick < 65 ? static_cast<float>(tick) / 100.0f : 0.0f;
        processTick(machine, tick, input);
    }
    controls = machine.getControlBoxes({});
    controls[3][2].onInsert(0.5); // GLEN: close the gate halfway through the slot.
    controls[1][3].onInsert(0.0); // THRU off.
    controls[1][4].onInsert(1.0); // PLAY.
    juce::AudioBuffer<float> rendered;
    for (long tick = 66; tick <= 105; ++tick)
        processTick(machine, tick, 0.0f, &rendered);
    // Playback begins at tick 97.  Eight 10-sample callbacks later it should
    // still be reading capture tick 41, not racing ahead to tick 49.
    require(std::abs(rendered.getSample(0, 5) - 0.41f) < 1.0e-6f,
            "GLEN gates a zero-pitch grain without increasing its source speed");
}

void verifyPlaybackResumesAfterTransportAndSlotEdges()
{
    GrandadFxMachine machine;
    machine.prepareToPlay(1000.0, 10);
    machine.setSecondsPerTick(0.01);
    machine.setProcessingEnabled(true);
    captureOneBar(machine, 0.5f);
    auto controls = machine.getControlBoxes({});
    controls[1][3].onInsert(0.0); // THRU off.
    controls[1][4].onInsert(1.0); // PLAY establishes the desired running state.
    for (long tick = 66; tick <= 97; ++tick) processTick(machine, tick, 0.0f);
    require(machine.getPlayState() == GrandadFxMachine::PlayState::playing, "test setup starts GRANDAD");

    MachineBlockTimingView stopped { nullptr, 0, 10, false, false, false, true, false };
    machine.setBlockTiming(&stopped);
    juce::AudioBuffer<float> block(1, 10); block.clear(); machine.processAudioBuffer(block);
    require(machine.getPlayState() == GrandadFxMachine::PlayState::off, "transport stop silences GRANDAD");

    ModulationClockTick restartTick { 0, 129 };
    MachineBlockTimingView restarted { &restartTick, 1, 10, false, true, true, false, false };
    machine.setBlockTiming(&restarted); block.clear(); machine.processAudioBuffer(block);
    require(machine.getPlayState() == GrandadFxMachine::PlayState::playing,
            "transport start resumes desired GRANDAD playback on its bar boundary");

    machine.setProcessingEnabled(false);
    require(machine.getPlayState() == GrandadFxMachine::PlayState::off, "disabling the slot silences GRANDAD");
    machine.setProcessingEnabled(true);
    ModulationClockTick slotRestartTick { 0, 161 };
    MachineBlockTimingView slotRestart { &slotRestartTick, 1, 10, false, true, false, false, false };
    machine.setBlockTiming(&slotRestart); block.clear(); machine.processAudioBuffer(block);
    require(machine.getPlayState() == GrandadFxMachine::PlayState::playing,
            "re-enabling the slot resumes desired GRANDAD playback on its bar boundary");
}
}

int main()
{
    GrandadFxMachine machine;
    machine.prepareToPlay(1000.0, 10);
    machine.setSecondsPerTick(0.01);
    machine.setProcessingEnabled(true);

    // A fresh instance keeps its serial path audible.
    processTick(machine, 1, 0.25f);
    GrandadFxMachine::UiView view; machine.getUiView(view);
    require(!view.valid, "fresh GRANDAD starts without captured audio");

    captureOneBar(machine, 0.5f);
    machine.getUiView(view);
    require(view.valid, "completed capture publishes a usable buffer");

    auto controls = machine.getControlBoxes({});
    controls[1][3].onInsert(0.0); // THRU off
    controls[1][4].onInsert(1.0); // PLAY, bar queued
    juce::AudioBuffer<float> rendered;
    float peak = 0.0f;
    for (long tick = 66; tick <= 130; ++tick)
    {
        processTick(machine, tick, 0.0f, &rendered);
        for (int sample = 0; sample < rendered.getNumSamples(); ++sample) peak = juce::jmax(peak, std::abs(rendered.getSample(0, sample)));
    }
    require(machine.getPlayState() == GrandadFxMachine::PlayState::playing, "PLAY starts only on a bar boundary");
    require(peak > 0.05f, "playing GRANDAD emits its captured phrase with THRU off");

    verifyExactNeutralReplay(1);
    verifyExactNeutralReplay(4);
    verifyMeasuredBeatAlignment();
    verifyGateKeepsSourceSpeed();
    verifyPlaybackResumesAfterTransportAndSlotEdges();

    // A half-length grain gates its slot but does not disturb bar scheduling.
    GrandadFxMachine gate;
    gate.prepareToPlay(1000.0, 10); gate.setSecondsPerTick(0.01); gate.setProcessingEnabled(true);
    captureOneBar(gate, 0.5f);
    controls = gate.getControlBoxes({}); controls[3][2].onInsert(0.5); controls[1][3].onInsert(0.0); controls[1][4].onInsert(1.0);
    float firstHalf = 0.0f, secondHalf = 0.0f;
    for (long tick = 66; tick <= 130; ++tick)
    {
        processTick(gate, tick, 0.0f, &rendered);
        for (int sample = 0; sample < 10; ++sample)
        {
            if (tick < 113) firstHalf += std::abs(rendered.getSample(0, sample));
            else secondHalf += std::abs(rendered.getSample(0, sample));
        }
    }
    require(firstHalf > secondHalf * 1.5f, "50 percent grain length creates a rhythmic gate");

    // Replace and overdub have distinct deterministic write laws.
    GrandadFxMachine replace;
    replace.prepareToPlay(1000.0, 10); replace.setSecondsPerTick(0.01); replace.setProcessingEnabled(true);
    captureOneBar(replace, 0.2f);
    auto replaceControls = replace.getControlBoxes({});
    replaceControls[1][2].onInsert(1.0); // OVERDUB
    replaceControls[1][0].onInsert(1.0);
    for (long tick = 66; tick <= 129; ++tick) processTick(replace, tick, 0.3f);
    replaceControls = replace.getControlBoxes({}); replaceControls[1][3].onInsert(0.0); replaceControls[1][4].onInsert(1.0);
    peak = 0.0f;
    for (long tick = 130; tick <= 194; ++tick) { processTick(replace, tick, 0.0f, &rendered); peak = juce::jmax(peak, std::abs(rendered.getSample(0, 5))); }
    require(peak > 0.35f, "overdub adds dry input without feeding back wet output");

    juce::MemoryBlock state; machine.getStateInformation(state);
    GrandadFxMachine restored; restored.prepareToPlay(1000.0, 10);
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    restored.getUiView(view);
    require(!view.valid, "GRANDAD state preserves controls but not captured audio");
    return 0;
}
