#pragma once

#include <array>
#include <cstddef>

enum class ModulationSource : std::size_t
{
    lfo1, lfo2, lfo3, lfo4,
    clock1, clock2, clock3,
    /** One-sample pulse when a note reaches the stack. */
    noteTrigger,
    /** Persistent last note, interpreted destination-dependently. */
    lastNote,
    count
};

enum class ModulationDestination : std::size_t
{
    waveFrequency, waveSubFrequency, wavePosition, waveSubPosition,
    filterCutoff, filterResonance, filterAttack,
    /** LFO-rate targets; trigger sources reset phase when routed here. */
    lfo1Frequency, lfo2Frequency, lfo3Frequency, lfo4Frequency,
    samplerPosition,
    /** Final mixer pan for this stack. */
    stackPan,
    /** Free-running delay time, as a percentage offset from its base milliseconds. */
    delayTime,
    /** Four-operator FM synth: ratio-operator pitch, modulation index, feedback and waveform colour. */
    fmPitch, fmIndex, fmFeedback, fmColor,
    /** Song-level focused performance controls. They remain stack-local. */
    focus1, focus2, focus3, focus4, focus5, focus6, focus7, focus8,
    focus9, focus10, focus11, focus12, focus13, focus14, focus15, focus16,
    /** CHOP actions, direct controls and performance macros. */
    granularRecord, granularPlay, granularNext, granularTrigger, granularFreeze,
    granularStart, granularEnd, granularPosition, granularLength, granularCount,
    granularPitch, granularSpeed, granularSpread, granularSmear, granularShimmer,
    granularHarmony, granularScatter, granularFlow,
    /** GRANDAD bar-locked looper controls. */
    grandadRecord, grandadPlay, grandadStop, grandadLength, grandadPitchLow,
    grandadPitchHigh, grandadRandomStart,
    count
};

constexpr std::size_t kFocusedModulationDestinationCount = 16;
constexpr ModulationDestination focusDestinationForSlot(std::size_t slot) noexcept
{
    return static_cast<ModulationDestination>(static_cast<std::size_t>(ModulationDestination::focus1) + slot);
}

constexpr std::size_t kModulationSourceCount = static_cast<std::size_t>(ModulationSource::count);
constexpr std::size_t kModulationDestinationCount = static_cast<std::size_t>(ModulationDestination::count);

struct ModulationBlockView
{
    std::array<const float*, kModulationDestinationCount> values {};
    std::array<const unsigned char*, kModulationDestinationCount> pulses {};
    int numSamples = 0;

    float get(ModulationDestination destination, int sample) const noexcept
    {
        const auto index = static_cast<std::size_t>(destination);
        return sample >= 0 && sample < numSamples && values[index] != nullptr ? values[index][sample] : 0.0f;
    }

    bool isActive(ModulationDestination destination) const noexcept
    {
        return values[static_cast<std::size_t>(destination)] != nullptr;
    }

    bool pulse(ModulationDestination destination, int sample) const noexcept
    {
        const auto index = static_cast<std::size_t>(destination);
        return sample >= 0 && sample < numSamples && pulses[index] != nullptr && pulses[index][sample] != 0;
    }
};

struct ModulationClockTick
{
    int sampleOffset = 0;
    long tick = 0;
};

/** Allocation-free tracker timing supplied to machines for one audio block. */
struct MachineBlockTimingView
{
    const ModulationClockTick* ticks = nullptr;
    std::size_t tickCount = 0;
    int numSamples = 0;
    bool overflow = false;
    bool transportPlaying = false;
    bool transportStarted = false;
    bool transportStopped = false;
    bool transportReset = false;
};

enum class ObservedNoteKind : unsigned char { noteOn, noteOff, allOff };

/** Tonal note observed after sequencer dispatch to one stack. */
struct ObservedStackNote
{
    int sampleOffset = 0;
    unsigned short note = 0;
    unsigned short velocity = 0;
    std::size_t originatingCommandType = 0;
    ObservedNoteKind kind = ObservedNoteKind::noteOn;
};
