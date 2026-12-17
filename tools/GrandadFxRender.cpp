#include <JuceHeader.h>

#include <cmath>
#include <iostream>
#include <vector>

#include "machines/GrandadFxMachine.h"
#include "machines/DrumSynthMachine.h"

namespace
{
void usage()
{
    std::cerr << "Usage: grandad-render --output <wav> [--fixture drum|wave] [--bpm n] [--bars n] [--seconds n]\n"
                 "       grandad-render --analysis-dir <directory> [--bpm n]\n";
}

float fixtureSample(const juce::String& fixture, int sample, int samplesPerTick, double rate)
{
    const int tick = sample / samplesPerTick;
    if (fixture == "drum")
    {
        const int sixteenth = tick % 2;
        const int inBeat = tick % 8;
        if (sixteenth == 0 && (inBeat == 0 || inBeat == 4))
        {
            const int age = sample % (samplesPerTick * 2);
            return 0.7f * std::exp(-static_cast<float>(age) / static_cast<float>(rate * 0.035));
        }
        return 0.0f;
    }
    const double t = static_cast<double>(sample) / rate;
    return 0.35f * static_cast<float>(std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * t));
}

void writeMonoWav(const juce::File& file, const std::vector<float>& samples, double rate)
{
    std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
    if (stream == nullptr) throw std::runtime_error("Cannot open " + file.getFullPathName().toStdString());
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (writer == nullptr) throw std::runtime_error("Cannot create " + file.getFullPathName().toStdString());
    juce::AudioBuffer<float> buffer(1, static_cast<int>(samples.size()));
    if (!samples.empty()) buffer.copyFrom(0, 0, samples.data(), static_cast<int>(samples.size()));
    writer->writeFromAudioSampleBuffer(buffer, 0, buffer.getNumSamples());
}

void writeMonoF32(const juce::File& file, const std::vector<float>& samples)
{
    if (!file.replaceWithData(samples.data(), samples.size() * sizeof(float)))
        throw std::runtime_error("Cannot write " + file.getFullPathName().toStdString());
}

void renderDrumPatternBlock(DrumSynthMachine& drum, juce::AudioBuffer<float>& buffer,
                            int absoluteStart, int samplesPerTick)
{
    std::vector<MachineScheduledNote> events;
    const int blockEnd = absoluteStart + buffer.getNumSamples();
    const int firstTick = (absoluteStart + samplesPerTick - 1) / samplesPerTick;
    for (int tick = firstTick; tick * samplesPerTick < blockEnd; ++tick)
    {
        const int sample = tick * samplesPerTick;
        const int inBar = tick % 32;
        const auto add = [&](unsigned short note)
        {
            events.push_back({ sample - absoluteStart, note, 110, 1.0, false });
        };
        if (inBar == 0 || inBar == 16) add(72);       // kick
        if (inBar == 8 || inBar == 24) add(73);       // snare
        if (inBar % 4 == 0) add(74);                  // closed hat
    }
    drum.scheduleBlockNotes(events);
    juce::MidiBuffer midi;
    buffer.clear();
    drum.processBlock(buffer, midi);
}

struct AnalysisRender
{
    std::vector<float> captured, livePlayback, output;
};

AnalysisRender renderAnalysisCase(int grainCount, float pitchSemitones, bool through,
                                  double bpm, int samplesPerTick)
{
    constexpr double rate = 48000.0;
    constexpr int block = 128;
    constexpr int bars = 4;
    const int phraseSamples = bars * 32 * samplesPerTick;
    // REC is consumed after tick 1, hence capture begins at tick 33. PLAY is
    // submitted just after capture completes, then starts on the following bar.
    const int captureStart = 32 * samplesPerTick;
    const int captureEnd = captureStart + phraseSamples;
    const int playStart = captureEnd + 32 * samplesPerTick;
    const int end = playStart + phraseSamples;

    GrandadFxMachine machine;
    machine.prepareToPlay(rate, block);
    machine.setSecondsPerTick(60.0 / (bpm * 8.0));
    machine.setProcessingEnabled(true);
    auto controls = machine.getControlBoxes({});
    controls[1][1].onInsert(bars);
    controls[3][0].onInsert(bars);
    controls[3][1].onInsert(grainCount);
    controls[3][2].onInsert(1.0);
    controls[3][3].onInsert(pitchSemitones);
    controls[3][4].onInsert(pitchSemitones);
    controls[1][3].onInsert(through ? 1.0 : 0.0);
    controls[1][0].onInsert(1.0);

    DrumSynthMachine drum;
    drum.prepareToPlay(rate, block);
    drum.setSecondsPerTick(60.0 / (bpm * 8.0));

    AnalysisRender result;
    result.captured.reserve(static_cast<std::size_t>(phraseSamples));
    result.livePlayback.reserve(static_cast<std::size_t>(phraseSamples));
    result.output.reserve(static_cast<std::size_t>(phraseSamples));
    long trackerTick = 1;
    bool playSubmitted = false;
    juce::AudioBuffer<float> buffer(1, block);
    for (int absolute = 0; absolute < end; absolute += block)
    {
        std::array<ModulationClockTick, 8> ticks {};
        std::size_t tickCount = 0;
        for (int sample = 0; sample < block; ++sample)
            if ((absolute + sample) % samplesPerTick == 0)
                ticks[tickCount++] = { sample, trackerTick++ };
        const MachineBlockTimingView timing { ticks.data(), tickCount, block, false, true, false, false, false };
        machine.setBlockTiming(&timing);
        renderDrumPatternBlock(drum, buffer, absolute, samplesPerTick);
        const auto* dry = buffer.getReadPointer(0);
        for (int sample = 0; sample < block; ++sample)
        {
            const int at = absolute + sample;
            if (at >= captureStart && at < captureEnd) result.captured.push_back(dry[sample]);
            if (at >= playStart && at < end) result.livePlayback.push_back(dry[sample]);
        }
        machine.processAudioBuffer(buffer);
        const auto* rendered = buffer.getReadPointer(0);
        for (int sample = 0; sample < block; ++sample)
            if (absolute + sample >= playStart && absolute + sample < end) result.output.push_back(rendered[sample]);
        if (!playSubmitted && machine.getCaptureState() == GrandadFxMachine::CaptureState::ready)
        {
            controls = machine.getControlBoxes({});
            controls[1][4].onInsert(1.0);
            playSubmitted = true;
        }
    }
    if (result.captured.size() != static_cast<std::size_t>(phraseSamples)
        || result.output.size() != static_cast<std::size_t>(phraseSamples))
        throw std::runtime_error("Analysis render did not produce one complete phrase");
    return result;
}

int renderAnalysisSet(const juce::File& directory, double bpm)
{
    constexpr double rate = 48000.0;
    const int samplesPerTick = static_cast<int>(std::lround(rate * 60.0 / (bpm * 8.0)));
    directory.createDirectory();
    if (!directory.isDirectory()) throw std::runtime_error("Cannot create analysis directory");
    const auto one = renderAnalysisCase(1, 0.0f, false, bpm, samplesPerTick);
    const auto four = renderAnalysisCase(4, 0.0f, false, bpm, samplesPerTick);
    const auto pitched = renderAnalysisCase(4, 12.0f, false, bpm, samplesPerTick);
    const auto through = renderAnalysisCase(1, 0.0f, true, bpm, samplesPerTick);
    writeMonoWav(directory.getChildFile("captured-drum.wav"), one.captured, rate);
    writeMonoWav(directory.getChildFile("neutral-g1.wav"), one.output, rate);
    writeMonoWav(directory.getChildFile("neutral-g4.wav"), four.output, rate);
    writeMonoWav(directory.getChildFile("pitch-plus12-g4.wav"), pitched.output, rate);
    writeMonoWav(directory.getChildFile("live-drum.wav"), through.livePlayback, rate);
    writeMonoWav(directory.getChildFile("thru-on-g1.wav"), through.output, rate);
    // Retain exact callback samples for numerical regression analysis.  The
    // WAVs above remain the listening artefacts; these avoid any container
    // conversion obscuring a sample-level DSP comparison.
    writeMonoF32(directory.getChildFile("captured-drum.f32"), one.captured);
    writeMonoF32(directory.getChildFile("neutral-g1.f32"), one.output);
    writeMonoF32(directory.getChildFile("neutral-g4.f32"), four.output);
    writeMonoF32(directory.getChildFile("pitch-plus12-g4.f32"), pitched.output);
    writeMonoF32(directory.getChildFile("live-drum.f32"), through.livePlayback);
    writeMonoF32(directory.getChildFile("thru-on-g1.f32"), through.output);
    std::cout << "Wrote DrumSynth GRANDAD analysis set to " << directory.getFullPathName() << '\n';
    return 0;
}
}

int main(int argc, char* argv[])
{
    juce::String output, fixture = "drum", analysisDirectory;
    double bpm = 120.0, seconds = 8.0;
    int bars = 4;
    for (int index = 1; index < argc; ++index)
    {
        const juce::String argument(argv[index]);
        if (argument == "--output" && index + 1 < argc) output = argv[++index];
        else if (argument == "--analysis-dir" && index + 1 < argc) analysisDirectory = argv[++index];
        else if (argument == "--fixture" && index + 1 < argc) fixture = juce::String(argv[++index]).toLowerCase();
        else if (argument == "--bpm" && index + 1 < argc) bpm = std::atof(argv[++index]);
        else if (argument == "--bars" && index + 1 < argc) bars = std::atoi(argv[++index]);
        else if (argument == "--seconds" && index + 1 < argc) seconds = std::atof(argv[++index]);
        else { usage(); return 2; }
    }
    if ((!analysisDirectory.isEmpty() && !output.isEmpty()) || (analysisDirectory.isEmpty() && output.isEmpty())
        || (fixture != "drum" && fixture != "wave") || bpm <= 0.0 || bars < 1 || bars > 16 || seconds <= 0.0) { usage(); return 2; }
    try
    {
        if (!analysisDirectory.isEmpty()) return renderAnalysisSet(juce::File(analysisDirectory), bpm);

    constexpr double rate = 48000.0;
    constexpr int block = 128;
    const double secondsPerTick = 60.0 / (bpm * 8.0);
    const int samplesPerTick = juce::jmax(1, static_cast<int>(std::lround(rate * secondsPerTick)));
    GrandadFxMachine machine;
    machine.prepareToPlay(rate, block); machine.setSecondsPerTick(secondsPerTick); machine.setProcessingEnabled(true);
    auto controls = machine.getControlBoxes({}); controls[1][1].onInsert(bars); controls[1][0].onInsert(1.0);

    long tick = 1;
    int absolute = 0;
    juce::AudioBuffer<float> buffer(1, block);
    // First record the selected fixture. REC arms at tick one and begins at
    // the next four-beat boundary, exactly as it does in the tracker.
    while (machine.getCaptureState() != GrandadFxMachine::CaptureState::ready && absolute < static_cast<int>(rate * 40.0))
    {
        std::array<ModulationClockTick, 8> ticks {}; std::size_t tickCount = 0;
        for (int sample = 0; sample < block; ++sample)
            if ((absolute + sample) % samplesPerTick == 0) ticks[tickCount++] = { sample, tick++ };
        MachineBlockTimingView timing { ticks.data(), tickCount, block, false, true, false, false, false };
        machine.setBlockTiming(&timing);
        for (int sample = 0; sample < block; ++sample) buffer.setSample(0, sample, fixtureSample(fixture, absolute + sample, samplesPerTick, rate));
        machine.processAudioBuffer(buffer); absolute += block;
    }
    if (machine.getCaptureState() != GrandadFxMachine::CaptureState::ready) { std::cerr << "Capture failed\n"; return 1; }
    controls = machine.getControlBoxes({}); controls[1][3].onInsert(0.0); controls[1][4].onInsert(1.0);

    auto file = juce::File(output); std::unique_ptr<juce::OutputStream> stream(file.createOutputStream());
    if (stream == nullptr) { std::cerr << "Cannot open output\n"; return 1; }
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream,
        juce::AudioFormatWriterOptions{}.withSampleRate(rate).withNumChannels(1).withBitsPerSample(24));
    if (writer == nullptr) { std::cerr << "Cannot create WAV\n"; return 1; }
    const int outputSamples = static_cast<int>(seconds * rate);
    for (int written = 0; written < outputSamples; written += block)
    {
        std::array<ModulationClockTick, 8> ticks {}; std::size_t tickCount = 0;
        for (int sample = 0; sample < block; ++sample)
            if ((absolute + sample) % samplesPerTick == 0) ticks[tickCount++] = { sample, tick++ };
        MachineBlockTimingView timing { ticks.data(), tickCount, block, false, true, false, false, false };
        machine.setBlockTiming(&timing); buffer.clear(); machine.processAudioBuffer(buffer); writer->writeFromAudioSampleBuffer(buffer, 0, block); absolute += block;
    }
    std::cout << "Wrote " << file.getFullPathName() << " (" << fixture << ", " << bars << " bars)\n";
    return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
