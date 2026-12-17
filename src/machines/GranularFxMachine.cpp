#include "GranularFxMachine.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "MachineStateCodec.h"
#include "MachineUi.h"
#include "SequencerCommands.h"

namespace
{
constexpr int kStateVersion = 2;
constexpr float kPi = 3.14159265358979323846f;

template <typename Enum>
int wrapEnum(int value, int amount, int count)
{
    value = (value + (amount >= 0 ? 1 : -1)) % count;
    return value < 0 ? value + count : value;
}

int popcount12(std::uint16_t value) noexcept
{
    int result = 0;
    for (int bit = 0; bit < 12; ++bit) result += static_cast<int>((value >> bit) & 1u);
    return result;
}

const char* modeName(int value)
{
    constexpr const char* names[] { "TAPE", "STRCH", "CLOUD" };
    return names[juce::jlimit(0, 2, value)];
}

const char* selectionName(int value)
{
    constexpr const char* names[] { "LIN", "RAND", "REV", "PING", "HOLD" };
    return names[juce::jlimit(0, 4, value)];
}

const char* harmonyName(int value)
{
    constexpr const char* names[] { "ORIG", "OCT", "INT", "FOLLOW", "MATCH", "TRANS" };
    return names[juce::jlimit(0, 5, value)];
}

/** Compact pitch-class list for a 12-bit mask ("A,C,E"), "--" when empty. */
std::string maskName(std::uint16_t mask)
{
    if (mask == 0) return "--";
    constexpr const char* names[12] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    std::string out;
    for (int pc = 0; pc < 12; ++pc)
        if ((mask & static_cast<std::uint16_t>(1u << pc)) != 0)
        {
            if (!out.empty()) out += ',';
            out += names[pc];
        }
    return out;
}
}

GranularFxMachine::GranularFxMachine()
{
    for (auto& binding : focusedSlots) binding.store(-1);
    intervals[0].store(0); intervals[1].store(12); intervals[2].store(-12);
    intervals[3].store(7); intervals[4].store(-7);
    for (int bank = 0; bank < 2; ++bank)
    {
        uiBankRole[static_cast<std::size_t>(bank)].store(0);
        uiBankPlayhead[static_cast<std::size_t>(bank)].store(-1.0f);
        for (auto& value : waveformSnapshots[static_cast<std::size_t>(bank)]) value.store(0.0f);
    }
}

void GranularFxMachine::getUiBankView(int index, UiBankView& destination) const noexcept
{
    const auto bank = static_cast<std::size_t>(juce::jlimit(0, 1, index));
    destination.valid = uiBankRole[bank].load() != 0;
    destination.role = uiBankRole[bank].load();
    destination.recorded = uiBankRecorded[bank].load();
    destination.playhead = uiBankPlayhead[bank].load();
    destination.regionCount = uiBankRegionCount[bank].load();
    destination.selectedRegion = uiBankSelectedRegion[bank].load();
    for (int bin = 0; bin < kWaveBins; ++bin)
    {
        destination.minimum[static_cast<std::size_t>(bin)] = waveformSnapshots[bank][static_cast<std::size_t>(bin * 2)].load();
        destination.maximum[static_cast<std::size_t>(bin)] = waveformSnapshots[bank][static_cast<std::size_t>(bin * 2 + 1)].load();
    }
    for (int region = 0; region < 64; ++region)
    {
        destination.regionStart[static_cast<std::size_t>(region)] = uiRegions[bank][static_cast<std::size_t>(region * 2)].load();
        destination.regionEnd[static_cast<std::size_t>(region)] = uiRegions[bank][static_cast<std::size_t>(region * 2 + 1)].load();
    }
}

void GranularFxMachine::getUiVoiceGroups(std::array<int, kUiVoiceGroups>& destination) const noexcept
{
    for (int group = 0; group < kUiVoiceGroups; ++group)
        destination[static_cast<std::size_t>(group)] = uiVoiceGroups[static_cast<std::size_t>(group)].load();
}

void GranularFxMachine::prepareDsp(double sampleRate, int samplesPerBlock)
{
    const double preparedRate = sanitizedSampleRate(sampleRate);
    const bool rateChanged = std::abs(preparedRate - currentSampleRate) > 0.5;
    currentSampleRate = preparedRate;
    preparedBlockSize = juce::jmax(1, samplesPerBlock);
    const int capacity = juce::jmax(1, static_cast<int>(std::ceil(currentSampleRate * kBankSeconds)));
    for (auto& bank : banks)
    {
        bank.samples.assign(static_cast<std::size_t>(capacity), 0.0f);
        bank.length = bank.tickCount = bank.segmentCount = bank.candidateCount = 0;
        bank.valid = false;
    }
    if (rateChanged) invalidateAudio();
}

void GranularFxMachine::clearTransientState()
{
    activeCount = 0;
    for (auto& voice : voices) voice.active = false;
    heldNoteCounts.fill(0);
    currentMask = lastNonEmptyMask = 0;
    captureBank = -1;
    captureRequest.store(0);
    playbackState.store(static_cast<int>(PlaybackState::off));
    releaseGain = 0.0f;
    tapePosition = grainScanPhase = grainPhase = 0.0;
    crossfadeBank = -1;
    bankMix = 1.0f;
    fadeTapeCandidate = -1;
    lastTapeCandidate = -1;
    regionMix = 0.0f;
    playRetrigger = false;
    neutralSamplePosition = 0.0;
    activeVoiceCount.store(0);
}

void GranularFxMachine::invalidateAudio() noexcept
{
    clearTransientState();
    playbackBank = -1;
    for (auto& bank : banks) { bank.valid = false; bank.length = 0; }
    captureState.store(static_cast<int>(CaptureState::empty));
    captureProgress.store(0.0f);
    playbackProgress.store(0.0f);
}

void GranularFxMachine::setSecondsPerTick(double seconds)
{
    if (std::isfinite(seconds) && seconds > 0.0) secondsPerTick = seconds;
}

void GranularFxMachine::setProcessingEnabled(bool enabled)
{
    if (processingEnabled && !enabled) cancelPendingAndRelease();
    processingEnabled = enabled;
}

void GranularFxMachine::allNotesOff()
{
    heldNoteCounts.fill(0);
    currentMask = lastNonEmptyMask = 0;
    cancelPendingAndRelease();
}

void GranularFxMachine::cancelPendingAndRelease() noexcept
{
    if (getCaptureState() == CaptureState::armed || getCaptureState() == CaptureState::recording)
    {
        captureBank = -1;
        captureRequest.store(0);
        captureState.store(playbackBank >= 0 ? static_cast<int>(CaptureState::ready)
                                             : static_cast<int>(CaptureState::empty));
    }
    if (getPlaybackState() == PlaybackState::playing || getPlaybackState() == PlaybackState::queued)
        playbackState.store(static_cast<int>(PlaybackState::release));
}

void GranularFxMachine::requestCapture(bool requested) noexcept
{
    if (!requested)
    {
        captureRequest.store(0);
        if (getCaptureState() == CaptureState::armed) captureState.store(playbackBank >= 0 ? static_cast<int>(CaptureState::ready) : static_cast<int>(CaptureState::empty));
        return;
    }
    if (getCaptureState() == CaptureState::armed || getCaptureState() == CaptureState::recording) return;
    captureRequest.store(1);
    captureState.store(static_cast<int>(CaptureState::armed));
}

void GranularFxMachine::beginCapture(long tick) noexcept
{
    int target = playbackBank == 0 ? 1 : 0;
    const auto referenced = [this, target]
    {
        for (int index = 0; index < activeCount; ++index)
        {
            const auto& voice = voices[static_cast<std::size_t>(activeVoiceIndices[static_cast<std::size_t>(index)])];
            if (voice.active && voice.bank == target && voice.generation == banks[static_cast<std::size_t>(target)].generation) return true;
        }
        return false;
    };
    if (referenced() || crossfadeBank == target)
    {
        captureState.store(static_cast<int>(CaptureState::busy)); captureRequest.store(0); return;
    }

    const auto maxSamplesNeeded = static_cast<double>(recordLength.load() * 8) * secondsPerTick * currentSampleRate;
    if (maxSamplesNeeded > banks[static_cast<std::size_t>(target)].samples.size())
    {
        captureState.store(static_cast<int>(CaptureState::limit)); captureRequest.store(0); return;
    }
    auto& bank = banks[static_cast<std::size_t>(target)];
    bank.length = bank.tickCount = bank.segmentCount = bank.candidateCount = 0;
    bank.valid = false;
    captureBank = target;
    captureWrite = 0;
    captureExpectedSamples = juce::jmax(1, static_cast<int>(std::ceil(maxSamplesNeeded)));
    captureWaveBin = 0;
    captureWaveMin = 1.0f;
    captureWaveMax = -1.0f;
    for (auto& value : waveformSnapshots[static_cast<std::size_t>(target)]) value.store(0.0f);
    captureStartTick = static_cast<int>(tick);
    captureEndTick = captureStartTick + recordLength.load() * 8;
    // The start-tick boundary (handled right after this call) appends the
    // first tick offset, so the map indexes sample position by tick phase
    // 0..tickSpan without an off-by-one leading entry.
    addSegment(bank, 0, currentMask);
    captureState.store(static_cast<int>(CaptureState::recording));
    captureProgress.store(0.0f);
}

void GranularFxMachine::finishCapture() noexcept
{
    if (captureBank < 0) return;
    auto& bank = banks[static_cast<std::size_t>(captureBank)];
    bank.length = captureWrite;
    if (bank.segmentCount > 0) bank.segments[static_cast<std::size_t>(bank.segmentCount - 1)].end = bank.length;
    if (bank.tickCount < kMaxTicks) bank.tickOffsets[static_cast<std::size_t>(bank.tickCount++)] = bank.length;
    bank.tickSpan = juce::jmax(1, captureEndTick - captureStartTick);
    bank.generation = nextGeneration++;
    bank.valid = bank.length > 0;
    buildCandidates(bank);
    if (bank.valid)
    {
        // Crossfade from the outgoing generation over a bounded 10 ms rather
        // than switching the read pointer abruptly.
        if (playbackBank >= 0 && playbackBank != captureBank && banks[static_cast<std::size_t>(playbackBank)].valid)
        {
            crossfadeBank = playbackBank;
            bankMix = 0.0f;
        }
        playbackBank = captureBank;
        tapePosition = 0.0;
        neutralSamplePosition = 0.0;
        grainScanPhase = 0.0;
        selectedCandidate = 0;
        fadeTapeCandidate = -1;
        lastTapeCandidate = -1;
        regionMix = 0.0f;
        publishWaveform(bank);
        captureState.store(static_cast<int>(CaptureState::ready));
        if (playDesired.load() != 0)
        {
            releaseGain = 1.0f;
            playbackState.store(static_cast<int>(PlaybackState::playing));
        }
    }
    else captureState.store(static_cast<int>(CaptureState::empty));
    captureBank = -1;
    captureRequest.store(0);
    captureProgress.store(bank.valid ? 1.0f : 0.0f);
}

void GranularFxMachine::addSegment(Bank& bank, int offset, std::uint16_t mask) noexcept
{
    if (bank.segmentCount > 0)
    {
        auto& previous = bank.segments[static_cast<std::size_t>(bank.segmentCount - 1)];
        if (previous.mask == mask) return;
        previous.end = offset;
    }
    if (bank.segmentCount >= kMaxSegments) return;
    bank.segments[static_cast<std::size_t>(bank.segmentCount++)] = { offset, offset, mask, true };
}

double GranularFxMachine::tickToSample(const Bank& bank, double ticks) const noexcept
{
    const int offsetCount = juce::jmin(bank.tickCount, kMaxTicks);
    if (offsetCount < 2 || bank.length <= 0) return 0.0;
    ticks = juce::jlimit(0.0, static_cast<double>(offsetCount - 1), ticks);
    const int index = static_cast<int>(std::floor(ticks));
    const double fraction = ticks - static_cast<double>(index);
    const int first = bank.tickOffsets[static_cast<std::size_t>(index)];
    const int last = bank.tickOffsets[static_cast<std::size_t>(index + 1)];
    return static_cast<double>(first) + static_cast<double>(last - first) * fraction;
}

void GranularFxMachine::buildCandidates(Bank& bank) noexcept
{
    bank.candidateCount = 0;
    const int count = juce::jlimit(1, kMaxCandidates, chopCount.load());
    // Regions divide the recorded tick span (time), not the raw sample
    // count, so regions stay beat-aligned when the recording contained
    // tempo changes. Sample bounds come from the tick map.
    const int tickSpan = juce::jmax(1, bank.tickSpan);
    int segment = 0;
    for (int index = 0; index < count; ++index)
    {
        const int startTick = tickSpan * index / count;
        const int endTick = juce::jmax(startTick + 1, tickSpan * (index + 1) / count);
        const int first = static_cast<int>(tickToSample(bank, static_cast<double>(startTick)));
        const int last = juce::jmax(first + 1, static_cast<int>(tickToSample(bank, static_cast<double>(endTick))));
        // Representative mask (spec 5.3): the mask of the segment with the
        // greatest duration overlap, so chord-change transients at a region
        // edge do not leak extra pitch classes into the region.
        std::uint16_t mask = 0;
        int bestOverlap = 0;
        while (segment + 1 < bank.segmentCount && bank.segments[static_cast<std::size_t>(segment)].end <= first)
            ++segment;
        for (int itemIndex = segment; itemIndex < bank.segmentCount; ++itemIndex)
        {
            const auto& item = bank.segments[static_cast<std::size_t>(itemIndex)];
            if (item.start >= last) break;
            const int overlap = juce::jmin(item.end, last) - juce::jmax(item.start, first);
            if (overlap > bestOverlap) { bestOverlap = overlap; mask = item.mask; }
        }
        bank.candidates[static_cast<std::size_t>(bank.candidateCount++)] = { first, juce::jmin(last, bank.length), mask, index };
    }
    selectedCandidate = juce::jlimit(0, juce::jmax(0, bank.candidateCount - 1), selectedCandidate);
    appliedChopCount = count;
}

void GranularFxMachine::applyNoteEvent(const ObservedStackNote& event, int sampleOffset) noexcept
{
    if (event.originatingCommandType == static_cast<std::size_t>(CommandType::DrumSynth)) return;
    if (event.kind == ObservedNoteKind::allOff)
        heldNoteCounts.fill(0);
    else
    {
        const auto note = static_cast<std::size_t>(juce::jlimit(0, 127, static_cast<int>(event.note)));
        if (event.kind == ObservedNoteKind::noteOn) ++heldNoteCounts[note];
        else heldNoteCounts[note] = juce::jmax(0, heldNoteCounts[note] - 1);
    }
    currentMask = 0;
    for (int note = 0; note < 128; ++note) if (heldNoteCounts[static_cast<std::size_t>(note)] > 0) currentMask |= static_cast<std::uint16_t>(1u << (note % 12));
    if (currentMask != 0) lastNonEmptyMask = currentMask;
    if (captureBank >= 0 && getCaptureState() == CaptureState::recording)
        addSegment(banks[static_cast<std::size_t>(captureBank)], captureWrite + sampleOffset, currentMask);
    targetMaskSnapshot.store(currentMask != 0 ? currentMask : (restMode.load() == static_cast<int>(RestMode::hold) ? lastNonEmptyMask : 0));
}

void GranularFxMachine::handleBoundary(const ModulationClockTick& tick) noexcept
{
    if (playDesired.load() != 0 && freeze.load() == 0 && playbackBank >= 0)
    {
        // One chop boundary per captured region: region span in recorded ticks
        // divided across the region count (CHOP), so boundaries follow the
        // capture length rather than assuming a fixed four-beat recording.
        const int regions = juce::jmax(1, chopCount.load());
        const int recordedTicks = playbackBank >= 0 ? juce::jmax(1, banks[static_cast<std::size_t>(playbackBank)].tickSpan) : regions * 4;
        const int interval = juce::jmax(1, recordedTicks / regions);
        if (((tick.tick - 1) % interval) == 0) chooseNextRegion();
    }
    const bool qntBoundary = ((tick.tick - 1) % juce::jmax(1, quantiseTicks.load())) == 0;
    if (getCaptureState() == CaptureState::armed && qntBoundary)
        beginCapture(tick.tick);
    // Queued playback and G PLAY retriggers start on the next QNT boundary.
    if (qntBoundary)
    {
        if (getPlaybackState() == PlaybackState::queued)
        {
            playbackState.store(static_cast<int>(PlaybackState::playing));
            releaseGain = 1.0f;
        }
        if (playRetrigger)
        {
            playRetrigger = false;
            tapePosition = 0.0;
            grainScanPhase = 0.0;
            releaseGain = 1.0f;
        }
    }
    if (getCaptureState() != CaptureState::recording || captureBank < 0) return;
    if (tick.tick >= captureEndTick) { finishCapture(); return; }
    auto& bank = banks[static_cast<std::size_t>(captureBank)];
    if (bank.tickCount < kMaxTicks) bank.tickOffsets[static_cast<std::size_t>(bank.tickCount++)] = captureWrite;
    else { captureState.store(static_cast<int>(CaptureState::limit)); finishCapture(); }
}

float GranularFxMachine::focused(std::size_t parameter, int sample) const noexcept
{
    if (parameter >= focusedSlots.size() || modulationBlock == nullptr) return 0.0f;
    const int slot = focusedSlots[parameter].load(std::memory_order_relaxed);
    return slot >= 0 ? modulationBlock->get(focusDestinationForSlot(static_cast<std::size_t>(slot)), sample) : 0.0f;
}

float GranularFxMachine::continuous(ModulationDestination destination, std::size_t parameter, int sample) const noexcept
{
    const float dedicated = modulationBlock != nullptr ? modulationBlock->get(destination, sample) : 0.0f;
    return dedicated + focused(parameter, sample);
}

void GranularFxMachine::handleActions(int sample) noexcept
{
    if (stopRequest.exchange(0) != 0)
    {
        playDesired.store(0);
        cancelPendingAndRelease();
    }
    if (resetRequest.exchange(0) != 0)
        restoreHomeLoopOnAudioThread();
    if (playRequest.exchange(0) != 0)
    {
        playDesired.store(1);
        if (playbackBank >= 0 && banks[static_cast<std::size_t>(playbackBank)].valid)
        {
            tapePosition = 0.0;
            neutralSamplePosition = 0.0;
            grainScanPhase = 0.0;
            releaseGain = 1.0f;
            playbackState.store(static_cast<int>(PlaybackState::playing));
        }
    }
    if (nextRequest.exchange(0) != 0) { chooseNextRegion(); tapePosition = -1.0; }
    if (triggerRequest.exchange(0) != 0) spawnGrain(sample);
    if (retriggerRequest.exchange(0) != 0)
    {
        playDesired.store(1);
        if (getPlaybackState() == PlaybackState::playing) playRetrigger = true;
        else if (playbackBank >= 0 && banks[static_cast<std::size_t>(playbackBank)].valid)
            playbackState.store(static_cast<int>(PlaybackState::playing));
    }
    if (modulationBlock == nullptr) return;
    if (modulationBlock->pulse(ModulationDestination::granularRecord, sample)) requestCapture(true);
    if (modulationBlock->pulse(ModulationDestination::granularPlay, sample))
    {
        // G PLAY is an idempotent enable; while playing it requests a
        // retrigger at the next QNT boundary rather than an immediate reset.
        playDesired.store(1);
        if (getPlaybackState() == PlaybackState::playing) playRetrigger = true;
        else if (playbackBank >= 0 && banks[static_cast<std::size_t>(playbackBank)].valid)
            playbackState.store(static_cast<int>(PlaybackState::playing));
    }
    if (modulationBlock->pulse(ModulationDestination::granularNext, sample))
    {
        // G NEXT advances the selection once and explicitly resets the local
        // chop phase (spec 7); the out-of-range tape position re-enters the
        // new region at POS on the next render, crossfaded from the old one.
        chooseNextRegion();
        tapePosition = -1.0;
    }
    if (modulationBlock->pulse(ModulationDestination::granularTrigger, sample)) spawnGrain(sample);
    // G FRZ is a thresholded gate with hysteresis, never a pulse toggle. It
    // only takes precedence while a freeze route is actually installed.
    if (modulationBlock->isActive(ModulationDestination::granularFreeze))
    {
        const float level = modulationBlock->get(ModulationDestination::granularFreeze, sample);
        if (level >= 0.7f) freezeHigh = true;
        else if (level <= 0.3f) freezeHigh = false;
        freeze.store(freezeHigh ? 1 : 0);
    }
}

void GranularFxMachine::processAudioBuffer(juce::AudioBuffer<float>& buffer)
{
    const int samples = buffer.getNumSamples();
    if (samples <= 0 || buffer.getNumChannels() <= 0) return;
    nextTimingIndex = nextNoteIndex = 0;
    // SEED is the only writer of the PRNG state: the control (and state
    // restore) update just the atomic, and the audio thread applies a
    // changed seed here, so a reseed can never race the callback.
    const std::uint64_t seedValue = static_cast<std::uint64_t>(seed.load());
    if (seedValue != appliedSeed)
    {
        appliedSeed = seedValue;
        randomState = seedValue;
    }
    const bool reset = timing != nullptr && timing->transportReset;
    if (reset) { heldNoteCounts.fill(0); currentMask = lastNonEmptyMask = 0; cancelPendingAndRelease(); }
    if (timing != nullptr && timing->transportStopped) cancelPendingAndRelease();

    for (int sample = 0; sample < samples; ++sample)
    {
        while (timing != nullptr && nextTimingIndex < static_cast<int>(timing->tickCount)
               && timing->ticks[nextTimingIndex].sampleOffset == sample)
            handleBoundary(timing->ticks[nextTimingIndex++]);
        while (observedNotes != nullptr && nextNoteIndex < static_cast<int>(observedNotes->size())
               && (*observedNotes)[static_cast<std::size_t>(nextNoteIndex)].sampleOffset == sample)
            applyNoteEvent((*observedNotes)[static_cast<std::size_t>(nextNoteIndex++)], 0);
        handleActions(sample);
        rebuildCandidatesIfNeeded();
        // FINE is a 0.5-2x multiplier smoothed over roughly 20 ms.
        fineSpeedSmoothed += 0.001f * (juce::jlimit(0.5f, 2.0f, fineSpeed.load()) - fineSpeedSmoothed);
        // Performance macros are non-destructive effective transforms,
        // smoothed over roughly 20 ms; a zeroed macro restores the base sound.
        macroSmoothed[0] += 0.001f * (juce::jlimit(0.0f, 1.0f, smear.load() + continuous(ModulationDestination::granularSmear, 2, sample)) - macroSmoothed[0]);
        macroSmoothed[1] += 0.001f * (juce::jlimit(0.0f, 1.0f, shimmer.load() + continuous(ModulationDestination::granularShimmer, 3, sample)) - macroSmoothed[1]);
        macroSmoothed[2] += 0.001f * (juce::jlimit(0.0f, 1.0f, harmony.load() + continuous(ModulationDestination::granularHarmony, 4, sample)) - macroSmoothed[2]);
        macroSmoothed[3] += 0.001f * (juce::jlimit(0.0f, 1.0f, scatter.load() + continuous(ModulationDestination::granularScatter, 5, sample)) - macroSmoothed[3]);
        macroSmoothed[4] += 0.001f * (juce::jlimit(-1.0f, 1.0f, flow.load() + continuous(ModulationDestination::granularFlow, 6, sample)) - macroSmoothed[4]);

        float dry = 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) dry += buffer.getSample(channel, sample);
        dry /= static_cast<float>(buffer.getNumChannels());
        if (captureBank >= 0 && getCaptureState() == CaptureState::recording)
        {
            auto& bank = banks[static_cast<std::size_t>(captureBank)];
            if (captureWrite >= static_cast<int>(bank.samples.size())) { captureState.store(static_cast<int>(CaptureState::limit)); finishCapture(); }
            else
            {
                const float captured = std::isfinite(dry) ? dry : 0.0f;
                bank.samples[static_cast<std::size_t>(captureWrite++)] = captured;
                const int nextBin = juce::jlimit(0, kWaveBins - 1,
                    captureWrite * kWaveBins / juce::jmax(1, captureExpectedSamples));
                captureWaveMin = juce::jmin(captureWaveMin, captured);
                captureWaveMax = juce::jmax(captureWaveMax, captured);
                if (nextBin != captureWaveBin || captureWrite >= captureExpectedSamples)
                {
                    const auto b = static_cast<std::size_t>(juce::jlimit(0, kWaveBins - 1, captureWaveBin));
                    waveformSnapshots[static_cast<std::size_t>(captureBank)][b * 2].store(captureWaveMin);
                    waveformSnapshots[static_cast<std::size_t>(captureBank)][b * 2 + 1].store(captureWaveMax);
                    captureWaveBin = nextBin;
                    captureWaveMin = captured;
                    captureWaveMax = captured;
                }
                captureProgress.store(juce::jlimit(0.0f, 1.0f, static_cast<float>(captureWrite) / static_cast<float>(bank.samples.size())));
            }
        }

        const float ramp = 1.0f / juce::jmax(1.0f, static_cast<float>(currentSampleRate * 0.01));
        float wet = 0.0f;
        const bool bankReady = playDesired.load() != 0 && playbackBank >= 0 && banks[static_cast<std::size_t>(playbackBank)].valid;
        // Playback normally starts on the next QNT boundary (see handleBoundary).
        // It starts immediately only when the transport is stopped and no
        // modulation clock will arrive; a tick-free block during a running
        // transport must NOT start it, otherwise the start sample would
        // depend on the block size.
        if (bankReady && getPlaybackState() == PlaybackState::queued
            && (timing == nullptr || !timing->transportPlaying))
        {
            playbackState.store(static_cast<int>(PlaybackState::playing));
            releaseGain = 0.0f;
        }
        const bool playbackActive = getPlaybackState() == PlaybackState::playing
            || getPlaybackState() == PlaybackState::release;
        if (bankReady && playbackActive)
        {
            releaseGain = juce::jmin(1.0f, releaseGain + ramp);
            wet = mode.load() == static_cast<int>(Mode::tape) ? renderTape(sample) : renderGrains(sample);
            // SMEAR blends the direct tape path into the shared grain path;
            // at zero the direct path runs alone (no grain cost).
            if (mode.load() == static_cast<int>(Mode::tape) && macroSmoothed[0] > 0.001f)
                wet = (1.0f - macroSmoothed[0]) * wet + macroSmoothed[0] * renderGrains(sample);
            if (crossfadeBank >= 0 && mode.load() == static_cast<int>(Mode::tape))
            {
                const auto& oldBank = banks[static_cast<std::size_t>(crossfadeBank)];
                const float oldRead = oldBank.valid ? readTapePosition(crossfadeBank, selectedCandidate, tapePosition) : 0.0f;
                wet = wet * bankMix + oldRead * (1.0f - bankMix);
            }
        }
        else if (playbackActive)
        {
            wet = mode.load() == static_cast<int>(Mode::tape) ? renderTape(sample) : renderGrains(sample);
            releaseGain -= ramp;
            if (releaseGain <= 0.0f) { releaseGain = 0.0f; playbackState.store(static_cast<int>(PlaybackState::off)); activeCount = 0; }
        }
        // Generation crossfade (10 ms) completes even while playback is off so
        // the retiring bank is never held forever and blocks re-capture.
        if (crossfadeBank >= 0)
        {
            bankMix = juce::jmin(1.0f, bankMix + ramp);
            if (bankMix >= 1.0f) crossfadeBank = -1;
        }
        // THRU is an independent live-input monitor.  Captured playback has
        // no hidden mix law: with THRU off this is the loop alone; with it on
        // the two unity-gain signals deliberately sum.
        const float mixed = (thru.load() != 0 ? dry : 0.0f)
            + (playbackActive ? wet * releaseGain : 0.0f);
        const float safe = std::isfinite(mixed) ? juce::jlimit(-16.0f, 16.0f, mixed) : 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) buffer.setSample(channel, sample, safe);
    }
    // Explicit overflow handling: when tick events were dropped the capture
    // end boundary may never be observed. Finalise at the block edge so the
    // machine never holds stale armed/recording state across lost clocks.
    if (timing != nullptr && timing->overflow && getCaptureState() == CaptureState::recording)
        finishCapture();
    activeVoiceCount.store(activeCount);
    publishUiState();
    timing = nullptr; observedNotes = nullptr; modulationBlock = nullptr;
}

float GranularFxMachine::readCubic(const Bank& bank, double source, int regionStart, int regionEnd) const noexcept
{
    if (!bank.valid || bank.length <= 0) return 0.0f;
    regionStart = juce::jlimit(0, bank.length - 1, regionStart);
    regionEnd = juce::jlimit(regionStart + 1, bank.length, regionEnd);
    const int size = regionEnd - regionStart;
    while (source < regionStart) source += size;
    while (source >= regionEnd) source -= size;
    const int i1 = static_cast<int>(std::floor(source));
    const float t = static_cast<float>(source - i1);
    const auto at = [&bank, regionStart, regionEnd, size](int index)
    {
        while (index < regionStart) index += size;
        while (index >= regionEnd) index -= size;
        return bank.samples[static_cast<std::size_t>(index)];
    };
    if (t <= 0.0f) return at(i1);
    const float y0 = at(i1 - 1), y1 = at(i1), y2 = at(i1 + 1), y3 = at(i1 + 2);
    const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
    const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    return ((a * t + b) * t + (-0.5f * y0 + 0.5f * y2)) * t + y1;
}

float GranularFxMachine::readTapePosition(int bankIndex, int candidateIndex, double phase) const noexcept
{
    const auto& bank = banks[static_cast<std::size_t>(bankIndex)];
    if (!bank.valid || bank.candidateCount == 0 || bank.tickSpan <= 0) return 0.0f;
    const int count = juce::jmax(1, bank.candidateCount);
    const int index = juce::jlimit(0, count - 1, candidateIndex);
    const double span = static_cast<double>(bank.tickSpan);
    // Region: the candidate's equal tick division, clamped to STRT/END.
    double regionStart = span * static_cast<double>(index) / static_cast<double>(count);
    double regionEnd = span * static_cast<double>(index + 1) / static_cast<double>(count);
    const float startValue = juce::jlimit(0.0f, 0.99f, start.load());
    const float endValue = juce::jlimit(startValue + 0.001f, 1.0f, end.load());
    regionStart = juce::jmax(regionStart, span * startValue);
    regionEnd = juce::jmin(regionEnd, span * endValue);
    regionEnd = juce::jmax(regionStart + 1.0, regionEnd);
    const int first = static_cast<int>(tickToSample(bank, regionStart));
    const int last = juce::jmax(first + 1, static_cast<int>(tickToSample(bank, regionEnd)));
    const int regionSamples = juce::jmax(1, last - first);
    double offset = std::fmod(tickToSample(bank, phase) - first, static_cast<double>(regionSamples));
    if (offset < 0.0) offset += regionSamples;
    return readCubic(bank, first + offset, first, last);
}

bool GranularFxMachine::isNeutralTapeLoop() const noexcept
{
    const auto near = [](float value, float expected) { return std::abs(value - expected) < 0.000001f; };
    return mode.load() == static_cast<int>(Mode::tape)
        && chopCount.load() == 1 && selection.load() == static_cast<int>(Selection::linear)
        && near(speed.load(), 1.0f) && near(fineSpeed.load(), 1.0f)
        && near(start.load(), 0.0f) && near(end.load(), 1.0f) && near(position.load(), 0.0f)
        && near(pitch.load(), 0.0f) && freeze.load() == 0
        && near(smear.load(), 0.0f) && near(shimmer.load(), 0.0f) && near(harmony.load(), 0.0f)
        && near(scatter.load(), 0.0f) && near(flow.load(), 0.0f)
        && near(macroSmoothed[0], 0.0f) && near(macroSmoothed[1], 0.0f)
        && near(macroSmoothed[2], 0.0f) && near(macroSmoothed[3], 0.0f) && near(macroSmoothed[4], 0.0f);
}

void GranularFxMachine::restoreHomeLoopOnAudioThread() noexcept
{
    // RLEN/QNT and captured banks are intentionally retained for performance.
    chopCount.store(1); mode.store(static_cast<int>(Mode::tape)); selection.store(static_cast<int>(Selection::linear));
    speed.store(1.0f); fineSpeed.store(1.0f); freeze.store(0); thru.store(0);
    start.store(0.0f); end.store(1.0f); position.store(0.0f); pitch.store(0.0f);
    densitySync.store(1); grainCount.store(1); grainLengthRelative.store(1); window.store(static_cast<int>(Window::hann));
    densityRate.store(8.0f); grainLength.store(1.25f); grainMs.store(80.0f);
    spread.store(0.0f); jitter.store(0.0f); detune.store(0.0f);
    smear.store(0.0f); shimmer.store(0.0f); harmony.store(0.0f); scatter.store(0.0f); flow.store(0.0f);
    harmonyMode.store(static_cast<int>(HarmonyMode::original)); restMode.store(static_cast<int>(RestMode::hold)); strictHarmony.store(0);
    seed.store(1);
    static constexpr std::array<int, 5> homeIntervals { 0, 12, -12, 7, -7 };
    for (std::size_t index = 0; index < intervals.size(); ++index) intervals[index].store(homeIntervals[index]);
    activeCount = 0; for (auto& voice : voices) voice.active = false;
    crossfadeBank = -1; fadeTapeCandidate = lastTapeCandidate = -1; bankMix = 1.0f; regionMix = 0.0f;
    playRetrigger = false; nextRequest.store(0); triggerRequest.store(0); retriggerRequest.store(0);
    macroSmoothed.fill(0.0f); fineSpeedSmoothed = 1.0f;
    if (getCaptureState() == CaptureState::armed || getCaptureState() == CaptureState::recording)
    {
        captureBank = -1; captureRequest.store(0);
        captureState.store(playbackBank >= 0 ? static_cast<int>(CaptureState::ready) : static_cast<int>(CaptureState::empty));
    }
    if (playbackBank >= 0 && banks[static_cast<std::size_t>(playbackBank)].valid)
    {
        buildCandidates(banks[static_cast<std::size_t>(playbackBank)]);
        selectedCandidate = 0; tapePosition = 0.0; neutralSamplePosition = 0.0; grainScanPhase = 0.0;
        releaseGain = 1.0f; playDesired.store(1); playbackState.store(static_cast<int>(PlaybackState::playing));
    }
    else { playDesired.store(0); playbackState.store(static_cast<int>(PlaybackState::off)); }
}

float GranularFxMachine::renderTape(int sample) noexcept
{
    auto& bank = banks[static_cast<std::size_t>(playbackBank)];
    if (bank.candidateCount == 0 || bank.tickSpan <= 0) return 0.0f;
    if (isNeutralTapeLoop())
    {
        const int length = juce::jmax(1, bank.length);
        const int index = juce::jlimit(0, length - 1, static_cast<int>(neutralSamplePosition));
        const float result = bank.samples[static_cast<std::size_t>(index)];
        if (getPlaybackState() == PlaybackState::playing)
        {
            neutralSamplePosition += 1.0;
            if (neutralSamplePosition >= static_cast<double>(length)) neutralSamplePosition = 0.0;
        }
        playbackProgress.store(static_cast<float>(neutralSamplePosition / static_cast<double>(length)));
        scanSnapshot.store(playbackProgress.load());
        return result;
    }
    const int candidateIndex = juce::jlimit(0, bank.candidateCount - 1, selectedCandidate);
    const float startValue = juce::jlimit(0.0f, 0.99f, start.load() + 0.5f * continuous(ModulationDestination::granularStart, 12, sample));
    const float endValue = juce::jlimit(startValue + 0.001f, 1.0f, end.load() + 0.5f * continuous(ModulationDestination::granularEnd, 13, sample));
    const float positionValue = juce::jlimit(-1.0f, 1.0f, position.load() + 0.5f * continuous(ModulationDestination::granularPosition, 13, sample));
    const double span = static_cast<double>(bank.tickSpan);
    // Region in the tick domain: equal division of the recorded tick span,
    // clamped to STRT/END, mapped to samples through the tick map. This keeps
    // the tape beat-locked to the current tempo, including tempo changes.
    double regionStart = span * static_cast<double>(candidateIndex) / static_cast<double>(bank.candidateCount);
    double regionEnd = span * static_cast<double>(candidateIndex + 1) / static_cast<double>(bank.candidateCount);
    regionStart = juce::jmax(regionStart, span * startValue);
    regionEnd = juce::jmin(regionEnd, span * endValue);
    regionEnd = juce::jmax(regionStart + 1.0, regionEnd);
    const int first = static_cast<int>(tickToSample(bank, regionStart));
    const int last = juce::jmax(first + 1, static_cast<int>(tickToSample(bank, regionEnd)));
    const int regionSamples = juce::jmax(1, last - first);
    const double regionSpanTicks = regionEnd - regionStart;

    // G SPD is a +-2 octave multiplier over the continuous base SPD; FINE is
    // a smoothed 0.5-2x multiplier (smoothed per block by the caller).
    const float fine = fineSpeedSmoothed * std::exp2(focused(1, sample));
    const float rate = juce::jlimit(-8.0f, 8.0f, speed.load() * std::exp2(2.0f * continuous(ModulationDestination::granularSpeed, 0, sample)));

    // Bounded ~5 ms crossfade when the selected chop region changes.
    if (candidateIndex != lastTapeCandidate)
    {
        if (lastTapeCandidate >= 0) { fadeTapeCandidate = lastTapeCandidate; regionMix = 0.0f; }
        else { fadeTapeCandidate = -1; regionMix = 1.0f; }
        lastTapeCandidate = candidateIndex;
    }
    if (regionMix < 1.0f) regionMix = juce::jmin(1.0f, regionMix + 0.004f);

    if (tapePosition < regionStart || tapePosition >= regionEnd)
        tapePosition = regionStart + regionSpanTicks * juce::jlimit(0.0f, 1.0f, positionValue);
    const double advance = (1.0 / (secondsPerTick * currentSampleRate)) * static_cast<double>(rate * fine);
    double offset = std::fmod(tickToSample(bank, tapePosition) - first, static_cast<double>(regionSamples));
    if (offset < 0.0) offset += regionSamples;
    float result = readCubic(bank, first + offset, first, last);
    // Equal-power-ish seam smoothing prevents the short regions which make
    // CHOP fun from also producing a hard full-band click every cycle.
    const int seamSamples = juce::jlimit(1, juce::jmax(1, regionSamples / 4),
                                         static_cast<int>(currentSampleRate * 0.005));
    if (offset < seamSamples)
    {
        const float blend = static_cast<float>(offset / static_cast<double>(seamSamples));
        const float tail = readCubic(bank, last - seamSamples + offset, first, last);
        result = tail * (1.0f - blend) + result * blend;
    }
    else if (regionSamples - offset < seamSamples)
    {
        const float blend = static_cast<float>((regionSamples - offset) / static_cast<double>(seamSamples));
        const float head = readCubic(bank, first + (offset - (regionSamples - seamSamples)), first, last);
        result = head * (1.0f - blend) + result * blend;
    }
    if (fadeTapeCandidate >= 0 && regionMix < 1.0f)
    {
        const float oldRead = readTapePosition(playbackBank, fadeTapeCandidate, tapePosition);
        result = result * regionMix + oldRead * (1.0f - regionMix);
    }
    // The virtual tape only advances while actually sounding, so queued
    // playback starts from the requested position at the QNT boundary.
    const bool sounding = getPlaybackState() == PlaybackState::playing || getPlaybackState() == PlaybackState::release;
    if (freeze.load() == 0 && sounding)
    {
        tapePosition += advance;
        if (advance >= 0.0) { while (tapePosition >= regionEnd) tapePosition -= regionSpanTicks; }
        else { while (tapePosition < regionStart) tapePosition += regionSpanTicks; }
    }
    playbackProgress.store(static_cast<float>((tapePosition - regionStart) / juce::jmax(1.0, regionSpanTicks)));
    scanSnapshot.store(playbackProgress.load());
    return result;
}

/** The base birth rate (macro-free), for hop and SMEAR mapping. */
float GranularFxMachine::baseBirthRate(int sample, int regionLengthSamples) const noexcept
{
    const int modulatedCount = juce::jlimit(1, 64, grainCount.load() + static_cast<int>(std::lround(32.0f * continuous(ModulationDestination::granularCount, 8, sample))));
    if (densitySync.load() != 0)
    {
        // SYNC: GCNT births per nominal output chop, i.e. one region
        // traversed at neutral scan speed.
        const double regionSeconds = static_cast<double>(juce::jmax(1, regionLengthSamples)) / currentSampleRate;
        return static_cast<float>(modulatedCount) / juce::jmax(0.001, regionSeconds);
    }
    return densityRate.load() * std::exp2(3.0f * focused(7, sample));
}

float GranularFxMachine::birthRate(int sample, int regionLengthSamples) const noexcept
{
    // SMEAR moves density log-interpolated towards max(base, 20/s); it never
    // reduces the base rate (spec 6.1).
    const float base = juce::jmax(0.001f, baseBirthRate(sample, regionLengthSamples));
    const float smearValue = macroSmoothed[0];
    return smearValue <= 0.0f ? base
        : std::exp(std::log(base) * (1.0f - smearValue) + std::log(juce::jmax(base, 20.0f)) * smearValue);
}

void GranularFxMachine::spawnGrain(int sample) noexcept
{
    if (playbackBank < 0 || activeCount >= kMaxVoices) { droppedVoices.fetch_add(1); return; }
    auto& bank = banks[static_cast<std::size_t>(playbackBank)];
    if (!bank.valid || bank.length < 2) return;
    int freeIndex = 0;
    while (freeIndex < kMaxVoices && voices[static_cast<std::size_t>(freeIndex)].active) ++freeIndex;
    if (freeIndex == kMaxVoices) { droppedVoices.fetch_add(1); return; }
    const auto& candidate = bank.candidates[static_cast<std::size_t>(juce::jlimit(0, bank.candidateCount - 1, selectedCandidate))];
    auto& voice = voices[static_cast<std::size_t>(freeIndex)];
    voice = {};
    voice.active = true; voice.bank = playbackBank; voice.generation = bank.generation;
    voice.regionStart = candidate.start; voice.regionEnd = candidate.end;
    const float scatterValue = macroSmoothed[3];
    const float spreadValue = juce::jlimit(0.0f, 1.0f, spread.load() + 0.5f * continuous(ModulationDestination::granularSpread, 15, sample) + scatterValue * 0.5f);
    const float positionValue = juce::jlimit(-1.0f, 1.0f, position.load() + 0.5f * continuous(ModulationDestination::granularPosition, 13, sample));
    const int regionLength = juce::jmax(1, candidate.end - candidate.start);
    const float shimmerValue = macroSmoothed[1];
    // Grains are born centred on the virtual scan position (STRCH) or
    // dispersed around it (CLOUD), within the selected region. POS is a
    // signed local offset of up to one region.
    double scanOffset = std::fmod(tickToSample(bank, grainScanPhase) - candidate.start, static_cast<double>(regionLength));
    if (scanOffset < 0.0) scanOffset += regionLength;
    const double centre = candidate.start + scanOffset;
    // SHIM adds up to 8 ms of position spread on top of SPRD/JIT.
    const float spreadSamples = 0.5f * regionLength * (spreadValue + jitter.load() + focused(16, sample))
        + shimmerValue * 0.008f * static_cast<float>(currentSampleRate);
    double pos = std::fmod(centre + static_cast<double>(positionValue) * regionLength + randomBipolar() * spreadSamples - candidate.start,
                           static_cast<double>(regionLength));
    if (pos < 0.0) pos += regionLength;
    voice.position = candidate.start + pos;
    // HARM gates the pitch policy: at zero the recorded pitch is preserved.
    // At full macro at most half the births take a harmonic voice, keeping a
    // stable central stream (spec 5.2/6.1). With ORIG the layer is octave-only.
    int transposition = 0;
    const float harm = macroSmoothed[2];
    if (harm > 0.0f && static_cast<double>(randomU32()) < 0.5 * harm * static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
    {
        const auto policy = static_cast<HarmonyMode>(harmonyMode.load());
        if (policy == HarmonyMode::match || policy == HarmonyMode::transpose)
            transposition = selectedRegionTranspose;
        else
            transposition = harmonyTransposeFor(policy == HarmonyMode::original ? HarmonyMode::octave : policy, candidate);
    }
    // SHIM: up to 8 cents symmetric detune. DET (and its focus binding) are
    // 0-100 cent ranges applied after symbolic matching, per spec section 6.
    const float detuneCentres = (detune.load() + focused(17, sample)) * 100.0f;
    const float semitones = pitch.load() + continuous(ModulationDestination::granularPitch, 14, sample) * 24.0f
        + detuneCentres * randomBipolar() / 1200.0f
        + shimmerValue * 8.0f * randomBipolar() / 100.0f
        + transposition;
    voice.increment = std::pow(2.0, semitones / 12.0);
    const float lengthScale = std::exp2(2.0f * continuous(ModulationDestination::granularLength, 9, sample));
    // REL length scales the mean birth interval (one hop), following the SC
    // relative-control model, not a fixed quarter note. The base rate (not the
    // smeared one) defines the hop; SMEAR moves duration towards max(base,
    // 100 ms) log-interpolated, never reducing it (spec 6.1).
    const float baseRate = juce::jmax(0.001f, baseBirthRate(sample, regionLength));
    const float hopSeconds = 1.0f / baseRate;
    const float smearValue = macroSmoothed[0];
    float lengthValue;
    if (grainLengthRelative.load() != 0)
    {
        const float target = juce::jmax(grainLength.load(), 0.1f / hopSeconds);
        lengthValue = smearValue <= 0.0f ? grainLength.load()
            : std::exp(std::log(juce::jmax(0.0001f, grainLength.load())) * (1.0f - smearValue) + std::log(juce::jmax(0.0001f, target)) * smearValue);
    }
    else
    {
        const float target = juce::jmax(grainMs.load(), 100.0f);
        lengthValue = smearValue <= 0.0f ? grainMs.load()
            : std::exp(std::log(juce::jmax(0.5f, grainMs.load())) * (1.0f - smearValue) + std::log(juce::jmax(0.5f, target)) * smearValue);
    }
    const float seconds = (grainLengthRelative.load() != 0 ? lengthValue * hopSeconds : lengthValue * 0.001f) * lengthScale;
    // Round, not truncate: float hop/length products land just below integer
    // sample counts and truncation would shift the OLA overlap by a sample.
    voice.duration = juce::jlimit(2, static_cast<int>(currentSampleRate * 2.0), static_cast<int>(std::lround(seconds * currentSampleRate)));
    voice.window = static_cast<Window>(window.load());
    // SMEAR interpolates EDGE to HANN; latched at birth like the other grain
    // properties (spec 6.1). Other windows are unaffected.
    voice.windowBlend = voice.window == Window::edge ? macroSmoothed[0] : 0.0f;
    // OLA-coherent normalisation: at the mean birth rate the expected window
    // sum at any sample is (hop/length) * mean(window), so this gain keeps the
    // steady-state DC level of a constant source at unity in both STRCH (a
    // true overlap-add) and CLOUD (where it equals the energy normalisation).
    const float meanWindow = voice.window == Window::hann ? 0.5f
        : voice.window == Window::gaussian ? 0.45f : 1.0f;
    const float ratio = hopSeconds / juce::jmax(1e-6f, seconds);
    voice.gain = juce::jlimit(0.03125f, 32.0f, ratio / meanWindow);
    activeVoiceIndices[static_cast<std::size_t>(activeCount++)] = freeIndex;
}

float GranularFxMachine::renderGrains(int sample) noexcept
{
    int regionLength = 1;
    if (playbackBank >= 0)
    {
        const auto& candidate = banks[static_cast<std::size_t>(playbackBank)].candidates[
            static_cast<std::size_t>(juce::jlimit(0, banks[static_cast<std::size_t>(playbackBank)].candidateCount - 1, selectedCandidate))];
        regionLength = juce::jmax(1, candidate.end - candidate.start);
    }
    const float rate = birthRate(sample, regionLength);
    // SHIM adds up to 5% bounded interval jitter to the scheduler phase;
    // both come from the ~20 ms smoothed macros (spec 6.1).
    const float shimmerValue = macroSmoothed[1];
    const float flowValue = macroSmoothed[4];
    // Grains are only scheduled while sounding; queued playback must not
    // consume births before the QNT start boundary.
    const bool sounding = getPlaybackState() == PlaybackState::playing || getPlaybackState() == PlaybackState::release;
    if (sounding)
    {
        // SHIM: up to 5% interval jitter. FLOW: up to 40% bounded jitter.
        grainPhase += rate / currentSampleRate * (1.0f + randomBipolar() * (0.05f * shimmerValue + 0.4f * flowValue));
        int births = 0;
        while (grainPhase >= 1.0 && births++ < 8) { spawnGrain(sample); grainPhase -= 1.0; }
    }
    float sum = 0.0f;
    float coherentWeight = 0.0f;
    float energyWeight = 0.0f;
    int packed = 0;
    for (int index = 0; index < activeCount; ++index)
    {
        const int voiceIndex = activeVoiceIndices[static_cast<std::size_t>(index)];
        auto& voice = voices[static_cast<std::size_t>(voiceIndex)];
        if (!voice.active || voice.age >= voice.duration) { voice.active = false; continue; }
        const float phase = static_cast<float>(voice.age) / static_cast<float>(voice.duration);
        float envelope = 1.0f;
        if (voice.window == Window::hann) envelope = 0.5f - 0.5f * std::cos(2.0f * kPi * phase);
        else if (voice.window == Window::gaussian) { const float x = (phase - 0.5f) / 0.18f; envelope = std::exp(-0.5f * x * x); }
        else envelope = juce::jmin(1.0f, juce::jmin(phase * 20.0f, (1.0f - phase) * 20.0f));
        if (voice.windowBlend > 0.0f)
            envelope = envelope * (1.0f - voice.windowBlend) + (0.5f - 0.5f * std::cos(2.0f * kPi * phase)) * voice.windowBlend;
        const float weight = envelope * voice.gain;
        sum += readCubic(banks[static_cast<std::size_t>(voice.bank)], voice.position, voice.regionStart, voice.regionEnd) * weight;
        coherentWeight += weight;
        energyWeight += weight * weight;
        voice.position += voice.increment;
        ++voice.age;
        activeVoiceIndices[static_cast<std::size_t>(packed++)] = voiceIndex;
    }
    activeCount = packed;
    if (freeze.load() == 0 && sounding && playbackBank >= 0)
    {
        const auto& bank = banks[static_cast<std::size_t>(playbackBank)];
        const double span = static_cast<double>(juce::jmax(1, bank.tickSpan));
        // The grain scan follows the same virtual source tick phase as the
        // tape, so spawn position stays beat-locked to the current tempo.
        const float scanRate = juce::jlimit(-8.0f, 8.0f, speed.load() * std::exp2(2.0f * continuous(ModulationDestination::granularSpeed, 0, sample)));
        grainScanPhase += (1.0 / (secondsPerTick * currentSampleRate))
            * static_cast<double>(scanRate * fineSpeedSmoothed * std::exp2(focused(1, sample)));
        if (grainScanPhase >= span) { while (grainScanPhase >= span) grainScanPhase -= span; }
        else if (grainScanPhase < 0.0) { while (grainScanPhase < 0.0) grainScanPhase += span; }
        scanSnapshot.store(static_cast<float>(grainScanPhase / span));
    }
    // STRCH grains are strongly correlated, so coherent overlap-add needs a
    // sum-of-weights normaliser. CLOUD uses bounded energy normalisation.
    // max(1, ...) deliberately preserves sparse gaps when overlap is below 1.
    const float normaliser = mode.load() == static_cast<int>(Mode::stretch)
        ? juce::jmax(1.0f, coherentWeight)
        : juce::jmax(1.0f, std::sqrt(energyWeight));
    return juce::jlimit(-4.0f, 4.0f, sum / normaliser);
}

bool GranularFxMachine::selectHarmonicRegion(const Bank& bank) noexcept
{
    const std::uint16_t target = currentMask != 0 ? currentMask
        : (restMode.load() == static_cast<int>(RestMode::hold) ? lastNonEmptyMask : 0);
    if (target == 0) { fallbackStatus.store(1); return false; }
    const bool transposePolicy = harmonyMode.load() == static_cast<int>(HarmonyMode::transpose);
    // The base PIT, rounded to semitones, is included in scoring (a documented
    // approximation when non-integer); the latch stores only the region
    // transposition and PIT keeps being applied at grain birth.
    const int baseShift = static_cast<int>(std::lround(pitch.load()));
    for (std::size_t index = 0; index < static_cast<std::size_t>(bank.candidateCount); ++index)
    {
        const auto& candidate = bank.candidates[index];
        nearBestScore[index] = -std::numeric_limits<float>::infinity();
        nearBestShift[index] = 0;
        // Unknown (rest-only) candidates are rejected from the harmonic search
        // but remain available to ordinary playback.
        if (candidate.mask == 0) continue;
        // Shifts in |k| order; within a candidate the smallest |k| wins ties.
        for (int magnitude = 0; magnitude <= 12; ++magnitude)
        {
            for (int sign = (magnitude == 0 ? 1 : -1); sign <= 1; sign += 2)
            {
                const int k = sign * magnitude;
                if (k != 0 && !transposePolicy) continue;
                // Repeat penalty: low for non-HOLD selection, steering away
                // from the previously harmonic-picked region.
                const float score = scoreCandidate(candidate, k + baseShift, k)
                    - (static_cast<int>(index) == lastHarmonyCandidate ? 0.1f : 0.0f);
                if (score > nearBestScore[index])
                {
                    nearBestScore[index] = score;
                    nearBestShift[index] = k;
                }
            }
        }
    }
    float bestScore = -std::numeric_limits<float>::infinity();
    int bestIndex = -1;
    for (std::size_t index = 0; index < static_cast<std::size_t>(bank.candidateCount); ++index)
        if (std::isfinite(nearBestScore[index]) && nearBestScore[index] > bestScore)
        {
            bestScore = nearBestScore[index];
            bestIndex = static_cast<int>(index);
        }
    if (bestIndex < 0 || bestScore < -0.25f)
    {
        // No known candidate, or nothing above the compatibility floor: fall
        // back to ordinary order/pitch and expose the reason (spec 5.3).
        fallbackStatus.store(bestIndex < 0 ? 4 : 3);
        return false;
    }
    // Seeded weighted selection among near-best candidates (within 0.15 of
    // best) avoids repetitive texture while keeping the pick tonal.
    float total = 0.0f;
    for (std::size_t index = 0; index < static_cast<std::size_t>(bank.candidateCount); ++index)
        if (std::isfinite(nearBestScore[index]) && nearBestScore[index] >= bestScore - 0.15f)
            total += 1.0f / (1.0f + 10.0f * (bestScore - nearBestScore[index]));
    float pick = static_cast<float>(randomU32()) / static_cast<float>(std::numeric_limits<std::uint32_t>::max()) * total;
    int chosen = bestIndex;
    for (std::size_t index = 0; index < static_cast<std::size_t>(bank.candidateCount); ++index)
    {
        if (!std::isfinite(nearBestScore[index]) || nearBestScore[index] < bestScore - 0.15f) continue;
        pick -= 1.0f / (1.0f + 10.0f * (bestScore - nearBestScore[index]));
        if (pick <= 0.0f) { chosen = static_cast<int>(index); break; }
    }
    selectedCandidate = chosen;
    selectedRegionTranspose = nearBestShift[static_cast<std::size_t>(chosen)];
    lastHarmonyCandidate = chosen;
    transposeSnapshot.store(selectedRegionTranspose);
    recordedMaskSnapshot.store(bank.candidates[static_cast<std::size_t>(chosen)].mask);
    fallbackStatus.store(0);
    return true;
}

void GranularFxMachine::chooseNextRegion() noexcept
{
    if (playbackBank < 0) return;
    const auto& bank = banks[static_cast<std::size_t>(playbackBank)];
    if (bank.candidateCount == 0) return;
    const auto harmonyPolicy = static_cast<HarmonyMode>(harmonyMode.load());
    if ((harmonyPolicy == HarmonyMode::match || harmonyPolicy == HarmonyMode::transpose)
        && macroSmoothed[2] > 0.0f
        // HARM blends ordinary and harmonic selection; at zero the selection
        // and transposition are untouched (spec 5.2/5.3/6.1).
        && static_cast<double>(randomU32()) < static_cast<double>(macroSmoothed[2])
            * static_cast<double>(std::numeric_limits<std::uint32_t>::max()))
    {
        if (selectHarmonicRegion(bank)) return; // latched region + transposition
    }
    // Ordinary selection restores original order and pitch.
    selectedRegionTranspose = 0;
    const auto style = static_cast<Selection>(selection.load());
    if (style == Selection::hold) return;
    if (style == Selection::random) selectedCandidate = static_cast<int>(randomU32() % static_cast<std::uint32_t>(bank.candidateCount));
    else if (style == Selection::reverse) selectedCandidate = (selectedCandidate - 1 + bank.candidateCount) % bank.candidateCount;
    else if (style == Selection::pingPong)
    {
        selectedCandidate += pingDirection;
        if (selectedCandidate <= 0 || selectedCandidate >= bank.candidateCount - 1) pingDirection = -pingDirection;
        selectedCandidate = juce::jlimit(0, bank.candidateCount - 1, selectedCandidate);
    }
    else selectedCandidate = (selectedCandidate + 1) % bank.candidateCount;
}

float GranularFxMachine::scoreCandidate(const Candidate& candidate, int rotation, int latchShift) const noexcept
{
    std::uint16_t shifted = 0;
    for (int pc = 0; pc < 12; ++pc) if ((candidate.mask & (1u << pc)) != 0) shifted |= static_cast<std::uint16_t>(1u << ((pc + rotation + 24) % 12));
    const std::uint16_t target = currentMask != 0 ? currentMask : (restMode.load() == static_cast<int>(RestMode::hold) ? lastNonEmptyMask : 0);
    const int shared = popcount12(shifted & target), foreign = popcount12(shifted & ~target), missing = popcount12(target & ~shifted);
    if (strictHarmony.load() != 0 && foreign > 0) return -std::numeric_limits<float>::infinity();
    // Normalised by the union so subset regions (single notes, dyads) score
    // against full chords on comparable scales (spec 5.3).
    const int unionCount = std::max(1, popcount12(shifted | target));
    return (2.0f * shared - 3.0f * foreign - 0.5f * missing) / static_cast<float>(unionCount)
        - 0.015f * std::abs(latchShift);
}

int GranularFxMachine::harmonyTransposeFor(HarmonyMode selectedMode, const Candidate& candidate) noexcept
{
    // Per-grain policies only. MATCH/TRANS are region-selection policies that
    // latch at chop boundaries (selectHarmonicRegion).
    fallbackStatus.store(0);
    recordedMaskSnapshot.store(candidate.mask);
    if (selectedMode == HarmonyMode::original || candidate.mask == 0) return 0;
    if (selectedMode == HarmonyMode::octave)
    {
        const int choices[] { 0, 12, -12, 0 };
        return choices[randomU32() % 4];
    }
    if (selectedMode == HarmonyMode::interval) return intervals[randomU32() % intervals.size()].load();
    const std::uint16_t target = currentMask != 0 ? currentMask : (restMode.load() == static_cast<int>(RestMode::hold) ? lastNonEmptyMask : 0);
    if (target == 0 || candidate.mask == 0) { fallbackStatus.store(1); return 0; }
    if (selectedMode == HarmonyMode::follow)
    {
        if (popcount12(target) != 1 || popcount12(candidate.mask) != 1) { fallbackStatus.store(2); return 0; }
        int source = 0, destination = 0;
        while ((candidate.mask & (1u << source)) == 0) ++source;
        while ((target & (1u << destination)) == 0) ++destination;
        int delta = destination - source;
        while (delta > 6) delta -= 12;
        while (delta < -6) delta += 12;
        transposeSnapshot.store(delta); return delta;
    }
    return 0;
}

std::uint32_t GranularFxMachine::randomU32() noexcept
{
    randomState ^= randomState >> 12; randomState ^= randomState << 25; randomState ^= randomState >> 27;
    return static_cast<std::uint32_t>((randomState * 2685821657736338717ULL) >> 32);
}

float GranularFxMachine::randomBipolar() noexcept
{
    return static_cast<float>(randomU32()) / static_cast<float>(std::numeric_limits<std::uint32_t>::max()) * 2.0f - 1.0f;
}

void GranularFxMachine::publishWaveform(const Bank& bank) noexcept
{
    const int bankIndex = &bank == &banks[0] ? 0 : 1;
    for (int bin = 0; bin < kWaveBins; ++bin)
    {
        const int first = bank.length * bin / kWaveBins, last = juce::jmax(first + 1, bank.length * (bin + 1) / kWaveBins);
        float minimum = 1.0f, maximum = -1.0f;
        for (int sample = first; sample < last; ++sample) { const float value = bank.samples[static_cast<std::size_t>(sample)]; minimum = juce::jmin(minimum, value); maximum = juce::jmax(maximum, value); }
        waveformSnapshots[static_cast<std::size_t>(bankIndex)][static_cast<std::size_t>(bin * 2)].store(minimum);
        waveformSnapshots[static_cast<std::size_t>(bankIndex)][static_cast<std::size_t>(bin * 2 + 1)].store(maximum);
    }
}

void GranularFxMachine::rebuildCandidatesIfNeeded() noexcept
{
    if (playbackBank < 0) return;
    auto& bank = banks[static_cast<std::size_t>(playbackBank)];
    const int wanted = juce::jlimit(1, 64, chopCount.load());
    if (!bank.valid || wanted == appliedChopCount) return;
    buildCandidates(bank);
    // The next read starts cleanly in the revised region instead of using an
    // obsolete source range after an on-the-fly CHOP edit.
    lastTapeCandidate = -1;
}

void GranularFxMachine::publishUiState() noexcept
{
    std::array<int, kUiVoiceGroups> groups {};
    for (std::size_t index = 0; index < voices.size(); ++index)
        if (voices[index].active) ++groups[index / 8];
    for (int group = 0; group < kUiVoiceGroups; ++group)
        uiVoiceGroups[static_cast<std::size_t>(group)].store(groups[static_cast<std::size_t>(group)]);

    for (int index = 0; index < 2; ++index)
    {
        const auto& bank = banks[static_cast<std::size_t>(index)];
        int role = bank.valid ? 5 : 0; // READY
        if (index == captureBank && getCaptureState() == CaptureState::recording) role = 1;
        else if (index == playbackBank) role = 2;
        else if (index == crossfadeBank) role = 3;
        uiBankRole[static_cast<std::size_t>(index)].store(role);
        const float recorded = index == captureBank && captureExpectedSamples > 0
            ? static_cast<float>(captureWrite) / static_cast<float>(captureExpectedSamples)
            : (bank.valid ? 1.0f : 0.0f);
        uiBankRecorded[static_cast<std::size_t>(index)].store(juce::jlimit(0.0f, 1.0f, recorded));
        uiBankPlayhead[static_cast<std::size_t>(index)].store(index == playbackBank ? scanSnapshot.load() : -1.0f);
        const int count = bank.valid || index == captureBank ? juce::jmin(64, bank.candidateCount) : 0;
        uiBankRegionCount[static_cast<std::size_t>(index)].store(count);
        uiBankSelectedRegion[static_cast<std::size_t>(index)].store(index == playbackBank ? selectedCandidate : -1);
        for (int region = 0; region < 64; ++region)
        {
            float startValue = 0.0f, endValue = 0.0f;
            if (region < count && bank.length > 0)
            {
                const auto& candidate = bank.candidates[static_cast<std::size_t>(region)];
                startValue = static_cast<float>(candidate.start) / static_cast<float>(bank.length);
                endValue = static_cast<float>(candidate.end) / static_cast<float>(bank.length);
            }
            uiRegions[static_cast<std::size_t>(index)][static_cast<std::size_t>(region * 2)].store(startValue);
            uiRegions[static_cast<std::size_t>(index)][static_cast<std::size_t>(region * 2 + 1)].store(endValue);
        }
    }
}

std::vector<std::vector<UIBox>> GranularFxMachine::getControlBoxes(const MachineUiContext&)
{
    return buildControlGrid(true);
}

std::vector<std::vector<UIBox>> GranularFxMachine::getUIBoxes(const MachineUiContext&)
{
    return buildControlGrid(false);
}

std::vector<std::vector<UIBox>> GranularFxMachine::buildControlGrid(bool complete)
{
    constexpr int rows = 16;
    std::vector<std::vector<UIBox>> all(6, std::vector<UIBox>(rows));
    for (auto& column : all) for (auto& cell : column) { cell.kind = UIBox::Kind::None; cell.isDisabled = true; }
    const auto pair = [&all](int group, int row, const char* label, UIBox cell)
    {
        all[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)] = makeLabelCell(label);
        all[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)].isDisabled = true;
        cell.isDisabled = false; cell.focusKey = "grid-" + std::to_string(group * 2 + 1) + "-" + std::to_string(row);
        all[static_cast<std::size_t>(group * 2 + 1)][static_cast<std::size_t>(row)] = std::move(cell);
    };
    const auto floatCell = [](std::atomic<float>& value, float low, float high, float step, int decimals)
    {
        auto cell = makeAtomicFloatCell(value, step, low, high, decimals);
        cell.onInsert = [&value, low, high](double next) { if (std::isfinite(next)) value.store(juce::jlimit(low, high, static_cast<float>(next))); };
        return cell;
    };
    const auto intCell = [](std::atomic<int>& value, int low, int high)
    {
        UIBox cell = makeLabelCell(std::to_string(value.load()));
        cell.onAdjust = [&value, low, high](int direction, float) { value.store(juce::jlimit(low, high, value.load() + (direction >= 0 ? 1 : -1))); };
        cell.onInsert = [&value, low, high](double next) { if (std::isfinite(next)) value.store(juce::jlimit(low, high, static_cast<int>(std::lround(next)))); };
        cell.hasValueScale = true; cell.valueNorm = static_cast<float>(value.load() - low) / static_cast<float>(high - low);
        return cell;
    };
    const auto choiceCell = [](std::atomic<int>& value, int count, const std::function<std::string(int)>& name)
    {
        UIBox cell = makeLabelCell(name(value.load()));
        cell.onAdjust = [&value, count](int direction, float) { value.store(wrapEnum<int>(value.load(), direction, count)); };
        cell.onInsert = [&value, count](double next) { if (std::isfinite(next)) value.store(juce::jlimit(0, count - 1, static_cast<int>(std::lround(next)))); };
        return cell;
    };
    const auto captureStatus = getCaptureState();
    std::string recText = captureStatus == CaptureState::recording ? "REC"
        : captureStatus == CaptureState::armed ? "ARM"
        : captureStatus == CaptureState::busy ? "BUSY"
        : captureStatus == CaptureState::limit ? "LIMIT"
        : captureStatus == CaptureState::ready ? "READY"
        : "IDLE";
    if (captureStatus == CaptureState::recording)
        recText += " " + std::to_string(static_cast<int>(juce::jlimit(0.0f, 1.0f, captureProgress.load()) * 100.0f)) + '%';
    UIBox rec = makeLabelCell(recText);
    rec.onActivate = [this] { requestCapture(getCaptureState() != CaptureState::armed && getCaptureState() != CaptureState::recording); };
    rec.onInsert = [this](double value) { if (std::isfinite(value)) requestCapture(value >= 0.5); };
    pair(0, 0, "REC", std::move(rec));
    pair(0, 1, "RLEN", intCell(recordLength, 1, 32)); pair(0, 2, "QNT", intCell(quantiseTicks, 1, 32));
    UIBox play = makeToggleCell(playDesired.load() != 0, "OFF", "PLAY", [this](int, float)
    {
        if (playDesired.load() == 0) playRequest.store(1);
        else stopRequest.store(1);
    });
    play.onInsert = [this](double value)
    {
        if (!std::isfinite(value)) return;
        if (value >= 0.5) playRequest.store(1);
        else stopRequest.store(1);
    };
    if (playDesired.load() != 0 && getPlaybackState() == PlaybackState::playing)
        play.text += " " + std::to_string(static_cast<int>(juce::jlimit(0.0f, 1.0f, playbackProgress.load()) * 100.0f)) + '%';
    pair(0, 3, "PLAY", std::move(play)); pair(0, 4, "CHOP", intCell(chopCount, 1, 64));
    pair(0, 5, "SEL", choiceCell(selection, 5, [](int v){ return std::string(selectionName(v)); }));
    pair(0, 6, "MODE", choiceCell(mode, 3, [](int v){ return std::string(modeName(v)); }));
    pair(0, 7, "SPD", floatCell(speed, -4.0f, 4.0f, 0.25f, 2)); pair(0, 8, "FINE", floatCell(fineSpeed, 0.5f, 2.0f, 0.05f, 2));
    UIBox frozen = makeToggleCell(freeze.load() != 0, "RUN", "FRZ", [this](int, float){ freeze.store(freeze.load() == 0 ? 1 : 0); });
    frozen.onInsert = [this](double value){ if (std::isfinite(value)) freeze.store(value >= 0.5 ? 1 : 0); }; pair(0, 9, "FRZ", std::move(frozen));
    UIBox thruCell = makeToggleCell(thru.load() != 0, "OFF", "THRU", [this](int, float) { thru.store(thru.load() == 0 ? 1 : 0); });
    thruCell.onInsert = [this](double value) { if (std::isfinite(value)) thru.store(value >= 0.5 ? 1 : 0); };
    pair(0, 10, "THRU", std::move(thruCell)); pair(0, 11, "SMEAR", floatCell(smear, 0.0f, 1.0f, 0.01f, 2));
    pair(0, 12, "SHIM", floatCell(shimmer, 0.0f, 1.0f, 0.01f, 2)); pair(0, 13, "HARM", floatCell(harmony, 0.0f, 1.0f, 0.01f, 2));
    pair(0, 14, "SCAT", floatCell(scatter, 0.0f, 1.0f, 0.01f, 2)); pair(0, 15, "FLOW", floatCell(flow, -1.0f, 1.0f, 0.01f, 2));

    pair(1, 0, "DENS", floatCell(densityRate, 0.1f, 64.0f, 0.1f, 1)); pair(1, 1, "GCNT", intCell(grainCount, 1, 64));
    pair(1, 2, "RATE", intCell(densitySync, 0, 1)); pair(1, 3, "LEN", floatCell(grainLength, 0.03125f, 4.0f, 0.03125f, 3));
    pair(1, 4, "GLEN", intCell(grainLengthRelative, 0, 1)); pair(1, 5, "GMS", floatCell(grainMs, 1.0f, 2000.0f, 1.0f, 0));
    pair(1, 6, "STRT", floatCell(start, 0.0f, 0.99f, 0.01f, 2)); pair(1, 7, "END", floatCell(end, 0.01f, 1.0f, 0.01f, 2));
    pair(1, 8, "POS", floatCell(position, -1.0f, 1.0f, 0.01f, 2)); pair(1, 9, "PIT", floatCell(pitch, -24.0f, 24.0f, 1.0f, 0));
    pair(1, 10, "SPRD", floatCell(spread, 0.0f, 1.0f, 0.01f, 2)); pair(1, 11, "JIT", floatCell(jitter, 0.0f, 1.0f, 0.01f, 2));
    pair(1, 12, "DET", floatCell(detune, 0.0f, 1.0f, 0.01f, 2)); pair(1, 13, "WIN", choiceCell(window, 3, [](int v){ return v == 0 ? std::string("EDGE") : v == 1 ? std::string("HANN") : std::string("GAUSS"); }));

    pair(2, 0, "HMODE", choiceCell(harmonyMode, 6, [](int v){ return std::string(harmonyName(v)); }));
    pair(2, 1, "REST", choiceCell(restMode, 2, [](int v){ return v == 0 ? std::string("HOLD") : std::string("ORIG"); }));
    for (int index = 0; index < 5; ++index) pair(2, index + 2, ("I" + std::to_string(index + 1)).c_str(), intCell(intervals[static_cast<std::size_t>(index)], -24, 24));
    pair(2, 7, "STRICT", intCell(strictHarmony, 0, 1)); pair(2, 8, "SEED", intCell(seed, 1, 2147483646));
    UIBox source = makeLabelCell("STACK"); source.isDisabled = false; pair(2, 9, "SOURCE", std::move(source));
    UIBox target = makeLabelCell("STACK"); target.isDisabled = false; pair(2, 10, "TARGET", std::move(target));

    // Read-only live status: the page mirrors the atomic snapshots the audio
    // thread maintains (active voices, dropped grains, pitch-class metadata,
    // last applied transposition, fallback reason, scan position).
    const auto statusCell = [&all](int group, int row, const char* label, std::string text)
    {
        all[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)] = makeLabelCell(label);
        all[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)].isDisabled = true;
        auto cell = makeLabelCell(std::move(text));
        cell.isDisabled = false;
        all[static_cast<std::size_t>(group * 2 + 1)][static_cast<std::size_t>(row)] = std::move(cell);
    };
    statusCell(1, 14, "VOIC", std::to_string(getActiveVoiceCount()) + "/" + std::to_string(grainCount.load()));
    statusCell(1, 15, "DROP", std::to_string(getDroppedVoiceCount()));
    statusCell(2, 11, "TGTM", maskName(getTargetMaskSnapshot()));
    statusCell(2, 12, "RECM", maskName(getRecordedMaskSnapshot()));
    {
        const int tr = getTransposeSnapshot();
        statusCell(2, 13, "TRNS", tr == 0 ? std::string("0") : (tr > 0 ? "+" : "-") + std::to_string(std::abs(tr)));
    }
    {
        static constexpr const char* fallbackNames[] { "OK", "NO-TGT", "POLY", "FLOOR", "EMPTY" };
        statusCell(2, 14, "FALL", fallbackNames[static_cast<std::size_t>(juce::jlimit(0, 4, getFallbackStatus()))]);
    }
    statusCell(2, 15, "SCAN", std::to_string(static_cast<int>(juce::jlimit(0.0f, 1.0f, getScanSnapshot()) * 100.0f)) + '%');

    if (complete) return all;

    // The editor is one continuous performance page.  The complete logical
    // grid above remains the MCP/Focus surface; this is only a rearranged
    // view of those same cells plus display-only headers and RESET.
    constexpr int pageRows = 17;
    std::vector<std::vector<UIBox>> page(8, std::vector<UIBox>(pageRows));
    for (auto& column : page) for (auto& cell : column) { cell.kind = UIBox::Kind::None; cell.isDisabled = true; }
    const auto copyPair = [&all, &page](int sourceGroup, int sourceRow, int destinationPair, int destinationRow)
    {
        page[static_cast<std::size_t>(destinationPair * 2)][static_cast<std::size_t>(destinationRow)] = all[static_cast<std::size_t>(sourceGroup * 2)][static_cast<std::size_t>(sourceRow)];
        page[static_cast<std::size_t>(destinationPair * 2 + 1)][static_cast<std::size_t>(destinationRow)] = all[static_cast<std::size_t>(sourceGroup * 2 + 1)][static_cast<std::size_t>(sourceRow)];
    };
    const auto header = [&page](int row, const char* text)
    {
        auto cell = makeLabelCell(text); cell.isDisabled = true;
        page[0][static_cast<std::size_t>(row)] = std::move(cell);
        for (int column = 1; column < 8; ++column)
        {
            page[static_cast<std::size_t>(column)][static_cast<std::size_t>(row)].kind = UIBox::Kind::None;
            page[static_cast<std::size_t>(column)][static_cast<std::size_t>(row)].isDisabled = true;
        }
    };
    const auto action = [&page](int pairIndex, int row, const char* label, const char* value, std::function<void()> callback)
    {
        page[static_cast<std::size_t>(pairIndex * 2)][static_cast<std::size_t>(row)] = makeLabelCell(label);
        page[static_cast<std::size_t>(pairIndex * 2)][static_cast<std::size_t>(row)].isDisabled = true;
        auto cell = makeLabelCell(value); cell.onActivate = std::move(callback); cell.focusKey = "visual-action-" + std::to_string(row) + "-" + value;
        page[static_cast<std::size_t>(pairIndex * 2 + 1)][static_cast<std::size_t>(row)] = std::move(cell);
    };

    header(0, "CAPTURE / MONITOR");
    copyPair(0, 0, 0, 1); copyPair(0, 1, 1, 1); copyPair(0, 2, 2, 1); copyPair(0, 10, 3, 1);
    copyPair(0, 3, 0, 2);
    action(1, 2, "LOOP", "RESET", [this] { resetRequest.store(1); });

    header(3, "PLAYBACK");
    copyPair(0, 6, 0, 4); copyPair(0, 7, 1, 4); copyPair(0, 8, 2, 4); copyPair(0, 9, 3, 4);
    action(0, 5, "LOOP", "RETRIG", [this] { playRequest.store(1); });

    header(6, "CHOP / COUNT");
    copyPair(0, 4, 0, 7); copyPair(0, 5, 1, 7); copyPair(1, 6, 2, 7); copyPair(1, 7, 3, 7);
    copyPair(1, 8, 0, 8); copyPair(1, 1, 1, 8);
    action(2, 8, "REGN", "NEXT", [this] { nextRequest.store(1); });
    action(3, 8, "GRAIN", "TRIG", [this] { triggerRequest.store(1); });

    header(9, "GRAIN BEHAVIOUR");
    copyPair(1, 0, 0, 10); copyPair(1, 2, 1, 10); copyPair(1, 3, 2, 10); copyPair(1, 4, 3, 10);
    copyPair(1, 5, 0, 11); copyPair(1, 9, 1, 11); copyPair(1, 10, 2, 11); copyPair(1, 11, 3, 11);
    copyPair(1, 12, 0, 12); copyPair(1, 13, 1, 12); copyPair(0, 11, 2, 12); copyPair(0, 12, 3, 12);
    copyPair(0, 13, 0, 13); copyPair(0, 14, 1, 13); copyPair(0, 15, 2, 13); copyPair(2, 0, 3, 13);
    copyPair(2, 1, 0, 14); copyPair(2, 7, 1, 14); copyPair(2, 8, 2, 14); copyPair(2, 2, 3, 14);
    copyPair(2, 3, 0, 15); copyPair(2, 4, 1, 15); copyPair(2, 5, 2, 15); copyPair(2, 6, 3, 15);
    copyPair(1, 14, 0, 16); copyPair(1, 15, 1, 16); copyPair(2, 11, 2, 16); copyPair(2, 14, 3, 16);
    return page;
}

bool GranularFxMachine::cycleUiPanel(int direction)
{
    juce::ignoreUnused(direction);
    return false;
}

std::optional<std::pair<int, int>> GranularFxMachine::consumePreferredCursorPosition()
{
    auto result = preferredCursor; preferredCursor.reset(); return result;
}

void GranularFxMachine::setFocusedParameterBinding(std::size_t slot, const std::string& key)
{
    if (slot >= kFocusedModulationDestinationCount) return;
    for (auto& bound : focusedSlots) if (bound.load() == static_cast<int>(slot)) bound.store(-1);
    constexpr std::array<const char*, 18> keys { "grid-1-7", "grid-1-8", "grid-1-11", "grid-1-12", "grid-1-13", "grid-1-14", "grid-1-15", "grid-3-0", "grid-3-1", "grid-3-3", "grid-3-5", "grid-3-6", "grid-3-7", "grid-3-8", "grid-3-9", "grid-3-10", "grid-3-11", "grid-3-12" };
    for (std::size_t index = 0; index < keys.size(); ++index) if (key == keys[index]) focusedSlots[index].store(static_cast<int>(slot));
}

bool GranularFxMachine::supportsFocusedModulation(const std::string& key) const
{
    constexpr std::array<const char*, 18> keys { "grid-1-7", "grid-1-8", "grid-1-11", "grid-1-12", "grid-1-13", "grid-1-14", "grid-1-15", "grid-3-0", "grid-3-1", "grid-3-3", "grid-3-5", "grid-3-6", "grid-3-7", "grid-3-8", "grid-3-9", "grid-3-10", "grid-3-11", "grid-3-12" };
    return std::find(keys.begin(), keys.end(), key) != keys.end();
}

void GranularFxMachine::resetParameters() noexcept
{
    recordLength.store(4); quantiseTicks.store(8); chopCount.store(1); mode.store(0); selection.store(0);
    densitySync.store(1); grainCount.store(1); grainLengthRelative.store(1); window.store(1);
    harmonyMode.store(0); restMode.store(0); strictHarmony.store(0); seed.store(1);
    intervals[0].store(0); intervals[1].store(12); intervals[2].store(-12); intervals[3].store(7); intervals[4].store(-7);
    speed.store(1.0f); fineSpeed.store(1.0f); thru.store(1); start.store(0.0f); end.store(1.0f); position.store(0.0f); pitch.store(0.0f);
    densityRate.store(8.0f); grainLength.store(1.25f); grainMs.store(80.0f); spread.store(0.0f); jitter.store(0.0f); detune.store(0.0f);
    smear.store(0.0f); shimmer.store(0.0f); harmony.store(0.0f); scatter.store(0.0f); flow.store(0.0f); playDesired.store(0); freeze.store(0);
}

void GranularFxMachine::getStateInformation(juce::MemoryBlock& destination)
{
    juce::DynamicObject::Ptr root = new juce::DynamicObject();
    root->setProperty("version", kStateVersion); root->setProperty("rlen", recordLength.load()); root->setProperty("qnt", quantiseTicks.load());
    root->setProperty("play", playDesired.load()); root->setProperty("chop", chopCount.load()); root->setProperty("selection", selection.load()); root->setProperty("mode", mode.load());
    root->setProperty("speed", speed.load()); root->setProperty("fine", fineSpeed.load()); root->setProperty("freeze", freeze.load()); root->setProperty("thru", thru.load());
    root->setProperty("start", start.load()); root->setProperty("end", end.load()); root->setProperty("position", position.load()); root->setProperty("pitch", pitch.load());
    root->setProperty("density", densityRate.load()); root->setProperty("densmode", densitySync.load()); root->setProperty("gcount", grainCount.load());
    root->setProperty("glen", grainLength.load()); root->setProperty("lenmode", grainLengthRelative.load()); root->setProperty("gms", grainMs.load());
    root->setProperty("spread", spread.load()); root->setProperty("jitter", jitter.load()); root->setProperty("detune", detune.load()); root->setProperty("window", window.load());
    root->setProperty("smear", smear.load()); root->setProperty("shimmer", shimmer.load()); root->setProperty("harmony", harmony.load()); root->setProperty("scatter", scatter.load()); root->setProperty("flow", flow.load());
    root->setProperty("hmode", harmonyMode.load()); root->setProperty("rest", restMode.load()); root->setProperty("strict", strictHarmony.load()); root->setProperty("seed", seed.load());
    juce::Array<juce::var> savedIntervals; for (auto& value : intervals) savedIntervals.add(value.load()); root->setProperty("intervals", savedIntervals);
    writeMachineStateJson(destination, juce::var(root.get()));
}

void GranularFxMachine::setStateInformation(const void* data, int size)
{
    resetParameters();
    const auto parsed = parseMachineStateJson(data, size); if (parsed.isVoid()) return;
    recordLength.store(getIntProperty(parsed, "rlen", 4, 1, 32)); quantiseTicks.store(getIntProperty(parsed, "qnt", 8, 1, 32));
    playDesired.store(getBoolProperty(parsed, "play", false)); chopCount.store(getIntProperty(parsed, "chop", 1, 1, 64)); selection.store(getIntProperty(parsed, "selection", 0, 0, 4)); mode.store(getIntProperty(parsed, "mode", 0, 0, 2));
    speed.store(getFloatProperty(parsed, "speed", 1.0f, -4.0f, 4.0f)); fineSpeed.store(getFloatProperty(parsed, "fine", 1.0f, 0.5f, 2.0f)); freeze.store(getBoolProperty(parsed, "freeze", false)); thru.store(getBoolProperty(parsed, "thru", true));
    start.store(getFloatProperty(parsed, "start", 0.0f, 0.0f, 0.99f)); end.store(getFloatProperty(parsed, "end", 1.0f, 0.01f, 1.0f)); position.store(getFloatProperty(parsed, "position", 0.0f, 0.0f, 1.0f)); pitch.store(getFloatProperty(parsed, "pitch", 0.0f, -24.0f, 24.0f));
    densityRate.store(getFloatProperty(parsed, "density", 8.0f, 0.1f, 64.0f)); densitySync.store(getIntProperty(parsed, "densmode", 1, 0, 1));
    grainCount.store(getIntProperty(parsed, "gcount", 1, 1, 64)); grainLengthRelative.store(getIntProperty(parsed, "lenmode", 1, 0, 1)); grainLength.store(getFloatProperty(parsed, "glen", 1.25f, 0.03125f, 4.0f)); grainMs.store(getFloatProperty(parsed, "gms", 80.0f, 1.0f, 2000.0f));
    spread.store(getFloatProperty(parsed, "spread", 0.0f, 0.0f, 1.0f)); jitter.store(getFloatProperty(parsed, "jitter", 0.0f, 0.0f, 1.0f)); detune.store(getFloatProperty(parsed, "detune", 0.0f, 0.0f, 1.0f)); window.store(getIntProperty(parsed, "window", 1, 0, 2));
    smear.store(getFloatProperty(parsed, "smear", 0.0f, 0.0f, 1.0f)); shimmer.store(getFloatProperty(parsed, "shimmer", 0.0f, 0.0f, 1.0f)); harmony.store(getFloatProperty(parsed, "harmony", 0.0f, 0.0f, 1.0f)); scatter.store(getFloatProperty(parsed, "scatter", 0.0f, 0.0f, 1.0f)); flow.store(getFloatProperty(parsed, "flow", 0.0f, -1.0f, 1.0f));
    harmonyMode.store(getIntProperty(parsed, "hmode", 0, 0, 5)); restMode.store(getIntProperty(parsed, "rest", 0, 0, 1)); strictHarmony.store(getBoolProperty(parsed, "strict", false)); seed.store(getIntProperty(parsed, "seed", 1, 1, 2147483646));
    if (const auto* values = parsed.getProperty("intervals", juce::var()).getArray()) for (int index = 0; index < juce::jmin(5, values->size()); ++index) intervals[static_cast<std::size_t>(index)].store(juce::jlimit(-24, 24, static_cast<int>((*values)[index])));
    // The audio thread applies the restored SEED on its next block.
    invalidateAudio();
}
