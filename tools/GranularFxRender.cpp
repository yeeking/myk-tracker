#include <JuceHeader.h>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <vector>

#include "machines/GranularFxMachine.h"

namespace
{
void usage()
{
    std::cerr << "Usage: granular-fx-render --output <wav> [--rate Hz] [--block-size samples]\n"
                 "  [--seconds playback-seconds] [--seed n] [--chord \"60,64,67\"]\n"
                 "  [--set LABEL=value]...\n"
              << "  LABEL is any CHOP cell: RLEN, QNT, CHOP, SEL, MODE, SPD, FINE, FRZ, MIX,\n"
                 "  SMEAR, SHIM, HARM, SCAT, FLOW, DENS, GCNT, RATE, LEN, GLEN, GMS, STRT,\n"
                 "  END, POS, PIT, SPRD, JIT, DET, WIN, HMODE, REST, I1..I5, STRICT, SEED.\n"
                 "  Choice cells (SEL, MODE, WIN, HMODE, REST) accept a number or their\n"
                 "  displayed name (e.g. MODE=STRCH). The first matching cell (in page\n"
                 "  order) receives the value. The input signal is the sum of sines for\n"
                 "  the chord, held while capturing.\n";
}

/** Resolves a choice-cell name (SEL/MODE/WIN/HMODE/REST) to its index. */
int choiceIndexFor(const juce::String& label, const juce::String& name)
{
    const juce::String upper = name.toUpperCase();
    const auto find = [&upper](std::initializer_list<const char*> values) -> int
    {
        int index = 0;
        for (const char* value : values)
        {
            if (juce::String(value) == upper) return index;
            ++index;
        }
        return -1;
    };
    if (label == "SEL") return find({ "LIN", "RAND", "REV", "PING", "HOLD" });
    if (label == "MODE") return find({ "TAPE", "STRCH", "CLOUD" });
    if (label == "WIN") return find({ "EDGE", "HANN", "GAUSS" });
    if (label == "HMODE") return find({ "ORIG", "OCT", "INT", "FOLLOW", "MATCH", "TRANS" });
    if (label == "REST") return find({ "HOLD", "ORIG" });
    return -1;
}

/** Applies `LABEL=value` to the first matching cell, DRUM-render style. */
bool applyOverride(GranularFxMachine& chop, const juce::String& specification)
{
    const int equals = specification.indexOfChar('=');
    if (equals <= 0)
        return false;
    const auto label = specification.substring(0, equals).trim().toUpperCase();
    const auto valueText = specification.substring(equals + 1).trim();
    const auto valueUtf8 = valueText.toStdString();
    char* end = nullptr;
    double value = std::strtod(valueUtf8.c_str(), &end);
    if (end == valueUtf8.c_str() || *end != '\0' || !std::isfinite(value))
    {
        // Choice cells also accept their displayed name (TAPE, CLOUD, ...).
        const int index = choiceIndexFor(label, valueText);
        if (index < 0)
            return false;
        value = static_cast<double>(index);
    }

    auto cells = chop.getControlBoxes({});
    for (int group = 0; group < 3; ++group)
    {
        for (std::size_t row = 0; row < cells[static_cast<std::size_t>(group * 2)].size(); ++row)
        {
            if (juce::String(cells[static_cast<std::size_t>(group * 2)][row].text).toUpperCase() != label)
                continue;
            auto& control = cells[static_cast<std::size_t>(group * 2 + 1)][row];
            if (control.onInsert == nullptr)
                return false;
            control.onInsert(value);
            return true;
        }
    }
    return false;
}

double frequencyForNote(int note)
{
    return 440.0 * std::pow(2.0, (note - 69) / 12.0);
}
}

int main(int argc, char* argv[])
{
    juce::String outputPath;
    double sampleRate = 48000.0;
    int blockSize = 128;
    double seconds = 4.0;
    int seed = 1;
    juce::String chordText = "60,64,67";
    std::vector<juce::String> overrides;
    for (int index = 1; index < argc; ++index)
    {
        const juce::String argument(argv[index]);
        if (argument == "--output" && index + 1 < argc) outputPath = argv[++index];
        else if (argument == "--rate" && index + 1 < argc) sampleRate = std::atof(argv[++index]);
        else if (argument == "--block-size" && index + 1 < argc) blockSize = std::atoi(argv[++index]);
        else if (argument == "--seconds" && index + 1 < argc) seconds = std::atof(argv[++index]);
        else if (argument == "--seed" && index + 1 < argc) seed = std::atoi(argv[++index]);
        else if (argument == "--chord" && index + 1 < argc) chordText = argv[++index];
        else if (argument == "--set" && index + 1 < argc) overrides.emplace_back(argv[++index]);
        else { usage(); return 2; }
    }

    std::vector<int> chord;
    for (const auto& noteText : juce::StringArray::fromTokens(chordText, ",", {}))
    {
        const int note = std::atoi(noteText.toRawUTF8());
        if (note < 0 || note > 127) { usage(); return 2; }
        chord.push_back(note);
    }
    if (outputPath.isEmpty() || chord.empty() || sampleRate < 8000.0 || sampleRate > 192000.0
        || blockSize < 16 || blockSize > 4096 || seconds <= 0.0 || seed < 1 || seed > 2147483646)
    {
        usage();
        return 2;
    }

    GranularFxMachine chop;
    chop.prepareToPlay(sampleRate, blockSize);
    chop.setSecondsPerTick(0.01);
    for (const auto& overrideValue : overrides)
        if (!applyOverride(chop, overrideValue))
        {
            std::cerr << "Invalid --set value: " << overrideValue << '\n';
            return 2;
        }
    // The seed goes through the SEED cell so it follows the persisted path.
    if (!applyOverride(chop, "SEED=" + juce::String(seed)))
    {
        std::cerr << "Could not set SEED\n";
        return 2;
    }
    if (!applyOverride(chop, "QNT=1") || !applyOverride(chop, "REC=1"))
    {
        std::cerr << "Could not arm capture\n";
        return 2;
    }

    const int tickSamples = static_cast<int>(sampleRate * 0.01);
    const double amplitude = 0.35 / static_cast<double>(chord.size());
    juce::AudioBuffer<float> buffer(1, blockSize);
    auto fillInput = [&](int absolute)
    {
        buffer.clear();
        for (int i = 0; i < blockSize; ++i)
        {
            const double t = static_cast<double>(absolute + i) / sampleRate;
            float sum = 0.0f;
            for (int note : chord) sum += static_cast<float>(amplitude * std::sin(2.0 * juce::MathConstants<double>::pi * frequencyForNote(note) * t));
            buffer.setSample(0, i, sum);
        }
    };
    auto makeTicks = [&](int absolute, std::array<ModulationClockTick, 64>& ticks, long& tick)
    {
        ticks.fill({ 0, 0 });
        std::size_t count = 0;
        for (int i = 0; i < blockSize && count < ticks.size(); ++i)
            if ((absolute + i) % tickSamples == 0) ticks[count++] = { i, tick++ };
        return count;
    };

    // Capture phase: hold the chord from the first sample until the bank is
    // ready, then release it.
    long tick = 1;
    int absolute = 0;
    bool notesOn = false;
    for (int block = 0; block < 10000; ++block)
    {
        std::array<ModulationClockTick, 64> ticks {};
        const std::size_t count = makeTicks(absolute, ticks, tick);
        MachineBlockTimingView timing { ticks.data(), count, blockSize, false, true, false, false, false };
        chop.setBlockTiming(&timing);
        fillInput(absolute);
        if (!notesOn)
        {
            std::vector<ObservedStackNote> notes;
            for (int note : chord)
            {
                ObservedStackNote n;
                n.note = static_cast<unsigned short>(note);
                n.kind = ObservedNoteKind::noteOn;
                notes.push_back(n);
            }
            chop.scheduleObservedNotes(notes);
            notesOn = true;
        }
        if (chop.getCaptureState() == GranularFxMachine::CaptureState::ready)
        {
            std::vector<ObservedStackNote> notes;
            for (int note : chord)
            {
                ObservedStackNote n;
                n.note = static_cast<unsigned short>(note);
                n.kind = ObservedNoteKind::noteOff;
                notes.push_back(n);
            }
            chop.scheduleObservedNotes(notes);
        }
        chop.processAudioBuffer(buffer);
        absolute += blockSize;
        if (chop.getCaptureState() == GranularFxMachine::CaptureState::ready)
            break;
    }
    if (chop.getCaptureState() != GranularFxMachine::CaptureState::ready)
    {
        std::cerr << "Capture did not reach ready state\n";
        return 1;
    }

    if (!applyOverride(chop, "PLAY=1"))
    {
        std::cerr << "Could not start playback\n";
        return 2;
    }

    const juce::File destination(outputPath);
    destination.getParentDirectory().createDirectory();
    auto rawStream = destination.createOutputStream();
    if (rawStream == nullptr || !rawStream->openedOk())
    {
        std::cerr << "Could not open " << outputPath << " for writing\n";
        return 1;
    }
    std::unique_ptr<juce::OutputStream> stream = std::move(rawStream);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions()
                                           .withSampleRate(sampleRate)
                                           .withNumChannels(1)
                                           .withBitsPerSample(24));
    if (writer == nullptr)
    {
        std::cerr << "Could not create WAV writer\n";
        return 1;
    }

    // Playback phase: the transport (tick numbers and sample position)
    // continues from the capture so chop/QNT boundaries keep their phase.
    const int totalBlocks = static_cast<int>(std::ceil(sampleRate * seconds)) / blockSize + 1;
    for (int block = 0; block < totalBlocks; ++block)
    {
        std::array<ModulationClockTick, 64> ticks {};
        const std::size_t count = makeTicks(absolute, ticks, tick);
        MachineBlockTimingView timing { ticks.data(), count, blockSize, false, true, false, false, false };
        chop.setBlockTiming(&timing);
        buffer.clear();
        chop.processAudioBuffer(buffer);
        writer->writeFromAudioSampleBuffer(buffer, 0, blockSize);
        absolute += blockSize;
    }
    std::cout << destination.getFullPathName() << '\n';
    return 0;
}
