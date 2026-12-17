#include "GrandadFxMachine.h"

#include <algorithm>
#include <cmath>

#include "MachineStateCodec.h"
#include "MachineUi.h"
#include "SequencerCommands.h"

namespace
{
constexpr int kStateVersion = 1;

template <typename Atomic>
UIBox integerCell(Atomic& value, int low, int high)
{
    UIBox cell = makeLabelCell(std::to_string(value.load()));
    cell.hasValueScale = true;
    cell.valueNorm = static_cast<float>(value.load() - low) / static_cast<float>(juce::jmax(1, high - low));
    cell.onAdjust = [&value, low, high](int direction, float) { value.store(juce::jlimit(low, high, value.load() + (direction >= 0 ? 1 : -1))); };
    cell.onInsert = [&value, low, high](double next) { if (std::isfinite(next)) value.store(juce::jlimit(low, high, static_cast<int>(std::lround(next)))); };
    return cell;
}

const char* captureName(GrandadFxMachine::CaptureState state)
{
    switch (state)
    {
        case GrandadFxMachine::CaptureState::empty: return "IDLE";
        case GrandadFxMachine::CaptureState::armed: return "ARM";
        case GrandadFxMachine::CaptureState::recording: return "REC";
        case GrandadFxMachine::CaptureState::ready: return "READY";
        case GrandadFxMachine::CaptureState::limit: return "LIMIT";
        default: return "IDLE";
    }
}
}

GrandadFxMachine::GrandadFxMachine()
{
    for (auto& slot : focusedSlots) slot.store(-1);
    for (auto& bin : waveform) bin.store(0.0f);
    for (auto& position : uiBeatPositions) position.store(0.0f);
}

void GrandadFxMachine::prepareDsp(double rate, int samplesPerBlock)
{
    juce::ignoreUnused(samplesPerBlock);
    sampleRate = juce::jmax(1.0, rate);
    samples.assign(static_cast<std::size_t>(std::ceil(sampleRate * kBufferSeconds)), 0.0f);
    validSamples = validTicks = 0;
    clearTransientState();
}

void GrandadFxMachine::clearTransientState()
{
    captureState.store(static_cast<int>(validSamples > 0 ? CaptureState::ready : CaptureState::empty));
    playState.store(static_cast<int>(PlayState::off));
    recordRequest.store(0); playRequest.store(0); stopRequest.store(0); resumeRequest.store(0);
    captureWrite = captureExpected = captureTickCount = 0;
    phraseSamples = nextGrainSample = phrasePosition = 0.0;
    releaseGain = 0.0f; activeVoices = 0; currentSection = -1;
    for (auto& voice : voices) voice.active = false;
    updateUi();
}

void GrandadFxMachine::setSecondsPerTick(double seconds) { secondsPerTick = juce::jmax(1.0e-6, seconds); }

void GrandadFxMachine::setProcessingEnabled(bool enabled)
{
    const bool wasEnabled = processingEnabled;
    processingEnabled = enabled;
    if (!enabled)
    {
        cancelCapture();
        for (auto& voice : voices) voice.active = false;
        activeVoices = 0;
        releaseGain = 0.0f;
        playState.store(static_cast<int>(PlayState::off));
    }
    else if (!wasEnabled && desiredPlayback.load(std::memory_order_acquire) != 0)
    {
        // The next processing block queues this on a musical boundary.  This
        // avoids restarting mid-bar when a slot is re-enabled live.
        resumeRequest.store(1, std::memory_order_release);
    }
}

void GrandadFxMachine::allNotesOff()
{
    cancelCapture();
    for (auto& voice : voices) voice.active = false;
    activeVoices = 0;
    playState.store(static_cast<int>(PlayState::off));
}

void GrandadFxMachine::requestRecord(bool enabled) noexcept
{
    recordRequest.store(enabled ? 1 : -1, std::memory_order_release);
}

void GrandadFxMachine::cancelCapture() noexcept
{
    if (getCaptureState() == CaptureState::armed || getCaptureState() == CaptureState::recording)
        captureState.store(static_cast<int>(validSamples > 0 ? CaptureState::ready : CaptureState::empty));
    recordRequest.store(0);
}

void GrandadFxMachine::beginCapture(long tick) noexcept
{
    const int bars = captureBars.load();
    const int expected = static_cast<int>(std::ceil(static_cast<double>(bars * kTicksPerBar) * secondsPerTick * sampleRate));
    if (expected <= 0 || expected > static_cast<int>(samples.size()))
    {
        captureState.store(static_cast<int>(CaptureState::limit));
        return;
    }
    captureStartTick = tick;
    captureEndTick = tick + bars * kTicksPerBar;
    captureWrite = 0; captureExpected = expected; captureTickCount = 1; captureTicks[0] = 0;
    alignmentCandidateCount = 0; alignmentOffsetSamples = 0;
    uiAlignmentOffsetSamples.store(0); uiAlignmentOffsetMilliseconds.store(0); uiBeatCount.store(0);
    captureWaveBin = 0; captureWaveMin = 1.0f; captureWaveMax = -1.0f;
    for (auto& value : waveform) value.store(0.0f, std::memory_order_relaxed);
    captureState.store(static_cast<int>(CaptureState::recording));
}

void GrandadFxMachine::finishCapture() noexcept
{
    if (captureWrite <= 0)
    {
        captureState.store(static_cast<int>(validSamples > 0 ? CaptureState::ready : CaptureState::empty));
        return;
    }
    // The end-boundary tick is observed before its sample would be written.
    // Publish that terminal offset so a four-bar pass retains all 128 musical
    // intervals rather than reporting 127 and shortening neutral playback.
    if (captureTickCount < kMaxTicks
        && (captureTickCount == 0 || captureTicks[static_cast<std::size_t>(captureTickCount - 1)] != captureWrite))
        captureTicks[static_cast<std::size_t>(captureTickCount++)] = captureWrite;
    if (captureTickCount < 2)
    {
        captureState.store(static_cast<int>(validSamples > 0 ? CaptureState::ready : CaptureState::empty));
        return;
    }
    validSamples = captureWrite;
    validTicks = captureTickCount - 1;
    finalizeBeatAlignment();
    publishBeatGrid();
    captureState.store(static_cast<int>(CaptureState::ready));
    recordRequest.store(0);
    if (desiredPlayback.load(std::memory_order_acquire) != 0 && processingEnabled)
        playState.store(static_cast<int>(PlayState::queued));
}

void GrandadFxMachine::measureBeatAlignment(int captureTickIndex) noexcept
{
    if (alignmentCandidateCount >= static_cast<int>(alignmentOffsets.size())
        || captureTickIndex < 0 || captureTickIndex >= captureTickCount)
        return;
    const int boundary = captureTicks[static_cast<std::size_t>(captureTickIndex)];
    const int availableAfter = captureWrite - boundary;
    // The short window intentionally locks onto attack transients rather than
    // a kick's much later body peak. It is fully bounded and amortised over
    // capture ticks, never scanned wholesale at capture completion.
    const int window = juce::jmin(static_cast<int>(std::lround(sampleRate * 0.020)),
        juce::jmin(boundary, availableAfter));
    if (window < 2) return;
    const int first = juce::jmax(1, boundary - window);
    const int last = juce::jmin(captureWrite - 1, boundary + window);
    float strongest = 0.0f;
    int strongestAt = boundary;
    for (int sample = first; sample <= last; ++sample)
    {
        const float change = std::abs(samples[static_cast<std::size_t>(sample)]
            - samples[static_cast<std::size_t>(sample - 1)]);
        if (change > strongest) { strongest = change; strongestAt = sample; }
    }
    if (std::isfinite(strongest) && strongest > 0.0f)
    {
        alignmentOffsets[static_cast<std::size_t>(alignmentCandidateCount)] = strongestAt - boundary;
        alignmentStrengths[static_cast<std::size_t>(alignmentCandidateCount++)] = strongest;
    }
}

void GrandadFxMachine::finalizeBeatAlignment() noexcept
{
    alignmentOffsetSamples = 0;
    if (alignmentCandidateCount < 2) return;
    float maximum = 0.0f;
    for (int index = 0; index < alignmentCandidateCount; ++index)
        maximum = juce::jmax(maximum, alignmentStrengths[static_cast<std::size_t>(index)]);
    if (!(maximum > 1.0e-5f)) return;

    constexpr int bins = 41;
    std::array<float, bins> votes {};
    const int range = juce::jmax(1, static_cast<int>(std::lround(sampleRate * 0.020)));
    for (int index = 0; index < alignmentCandidateCount; ++index)
    {
        const float strength = alignmentStrengths[static_cast<std::size_t>(index)];
        if (strength < maximum * 0.15f) continue;
        const int offset = juce::jlimit(-range, range, alignmentOffsets[static_cast<std::size_t>(index)]);
        const int bin = juce::jlimit(0, bins - 1, static_cast<int>(std::lround(
            static_cast<float>(offset + range) * static_cast<float>(bins - 1) / static_cast<float>(range * 2))));
        votes[static_cast<std::size_t>(bin)] += strength;
    }
    int bestBin = 0;
    for (int bin = 1; bin < bins; ++bin)
        if (votes[static_cast<std::size_t>(bin)] > votes[static_cast<std::size_t>(bestBin)]) bestBin = bin;
    if (!(votes[static_cast<std::size_t>(bestBin)] > 0.0f)) return;
    float weightedOffset = 0.0f, weight = 0.0f;
    for (int index = 0; index < alignmentCandidateCount; ++index)
    {
        const float strength = alignmentStrengths[static_cast<std::size_t>(index)];
        if (strength < maximum * 0.15f) continue;
        const int offset = alignmentOffsets[static_cast<std::size_t>(index)];
        const int bin = juce::jlimit(0, bins - 1, static_cast<int>(std::lround(
            static_cast<float>(juce::jlimit(-range, range, offset) + range) * static_cast<float>(bins - 1) / static_cast<float>(range * 2))));
        if (std::abs(bin - bestBin) <= 1) { weightedOffset += static_cast<float>(offset) * strength; weight += strength; }
    }
    if (weight > 0.0f) alignmentOffsetSamples = juce::jlimit(-range, range, static_cast<int>(std::lround(weightedOffset / weight)));
}

void GrandadFxMachine::publishBeatGrid() noexcept
{
    const int beatCount = juce::jlimit(0, kMaxBeatMarkers, validTicks / 8 + 1);
    for (int beat = 0; beat < beatCount; ++beat)
    {
        const int sample = sampleAtCaptureTick(static_cast<double>(beat * 8));
        uiBeatPositions[static_cast<std::size_t>(beat)].store(juce::jlimit(0.0f, 1.0f,
            static_cast<float>(sample + alignmentOffsetSamples) / static_cast<float>(juce::jmax(1, validSamples))));
    }
    uiBeatCount.store(beatCount);
    uiAlignmentOffsetSamples.store(alignmentOffsetSamples);
    uiAlignmentOffsetMilliseconds.store(static_cast<int>(std::lround(static_cast<double>(alignmentOffsetSamples) * 1000.0 / sampleRate)));
}

void GrandadFxMachine::handleTick(const ModulationClockTick& tick) noexcept
{
    const bool bar = ((tick.tick - 1) % kTicksPerBar) == 0;
    if (getCaptureState() == CaptureState::armed && bar) beginCapture(tick.tick);
    if (getCaptureState() == CaptureState::recording)
    {
        const long relativeTick = tick.tick - captureStartTick;
        if (relativeTick >= 8 && relativeTick % 8 == 0)
            measureBeatAlignment(static_cast<int>(relativeTick - 8));
        if (tick.tick >= captureEndTick) { finishCapture(); }
        // beginCapture already inserted the zero offset for its start tick.
        // Do not append it again: the duplicate otherwise shifts the tick map
        // by one interval and turns a neutral full-phrase replay into a slow
        // resample.
        else if (captureTickCount < kMaxTicks)
        {
            if (captureTicks[static_cast<std::size_t>(captureTickCount - 1)] != captureWrite)
                captureTicks[static_cast<std::size_t>(captureTickCount++)] = captureWrite;
        }
        else { captureState.store(static_cast<int>(CaptureState::limit)); cancelCapture(); }
    }
    if (getPlayState() == PlayState::queued && bar && validSamples > 0)
        startPhrase(tick.sampleOffset);
}

void GrandadFxMachine::handleRequests(int sample) noexcept
{
    juce::ignoreUnused(sample);
    const int record = recordRequest.exchange(0, std::memory_order_acq_rel);
    if (record > 0 && getCaptureState() != CaptureState::recording)
        captureState.store(static_cast<int>(CaptureState::armed));
    else if (record < 0) cancelCapture();
    if (stopRequest.exchange(0) != 0)
    {
        desiredPlayback.store(0, std::memory_order_release);
        playState.store(static_cast<int>(PlayState::release));
        releaseGain = 1.0f;
    }
    if (playRequest.exchange(0) != 0)
    {
        desiredPlayback.store(1, std::memory_order_release);
        if (validSamples > 0)
            playState.store(static_cast<int>(PlayState::queued));
    }
    if (modulationBlock == nullptr) return;
    if (modulationBlock->pulse(ModulationDestination::grandadRecord, sample)) requestRecord(true);
    if (modulationBlock->pulse(ModulationDestination::grandadPlay, sample)) playRequest.store(1);
    if (modulationBlock->pulse(ModulationDestination::grandadStop, sample)) stopRequest.store(1);
}

int GrandadFxMachine::sampleAtCaptureTick(double tick) const noexcept
{
    if (validTicks <= 0 || validSamples <= 0) return 0;
    tick = juce::jlimit(0.0, static_cast<double>(validTicks), tick);
    const int low = juce::jlimit(0, validTicks - 1, static_cast<int>(std::floor(tick)));
    const double fraction = tick - static_cast<double>(low);
    const int first = captureTicks[static_cast<std::size_t>(low)];
    const int last = captureTicks[static_cast<std::size_t>(low + 1)];
    return juce::jlimit(0, validSamples, static_cast<int>(std::lround(first + (last - first) * fraction)));
}

void GrandadFxMachine::startPhrase(int sample) noexcept
{
    const int phraseBars = juce::jlimit(1, juce::jmax(1, validTicks / kTicksPerBar), playBars.load());
    phraseSamples = static_cast<double>(phraseBars * kTicksPerBar) * secondsPerTick * sampleRate;
    phrasePosition = 0.0;
    nextGrainSample = 0.0;
    releaseGain = 1.0f;
    playState.store(static_cast<int>(PlayState::playing));
    launchGrain(sample);
    const int count = juce::jlimit(1, 128, grainCount.load());
    nextGrainSample = phraseSamples / static_cast<double>(count);
}

std::uint32_t GrandadFxMachine::randomU32() noexcept
{
    randomState = randomState * 6364136223846793005ULL + 1442695040888963407ULL;
    return static_cast<std::uint32_t>(randomState >> 32);
}

float GrandadFxMachine::randomUnit() noexcept { return static_cast<float>(randomU32()) / static_cast<float>(std::numeric_limits<std::uint32_t>::max()); }

void GrandadFxMachine::launchGrain(int sample) noexcept
{
    if (validSamples <= 1 || validTicks <= 0) return;
    const int count = juce::jlimit(1, 128, grainCount.load());
    const int phraseTicks = juce::jmin(validTicks, juce::jmax(1, playBars.load()) * kTicksPerBar);
    int section = static_cast<int>(std::floor((phrasePosition / juce::jmax(1.0, phraseSamples)) * count));
    section = juce::jlimit(0, count - 1, section);
    const auto mod = [this, sample](ModulationDestination destination) { return modulationBlock != nullptr ? modulationBlock->get(destination, sample) : 0.0f; };
    float chance = juce::jlimit(0.0f, 1.0f, randomStart.load() + 0.5f * (focused(3, sample) + mod(ModulationDestination::grandadRandomStart)));
    const bool randomisedStart = randomUnit() < chance;
    if (randomisedStart) section = static_cast<int>(randomU32() % static_cast<std::uint32_t>(count));
    int first = sampleAtCaptureTick(static_cast<double>(phraseTicks * section) / count);
    int last = juce::jmax(first + 1, sampleAtCaptureTick(static_cast<double>(phraseTicks * (section + 1)) / count));
    // Normal sequential playback deliberately remains sample-identical at
    // neutral settings. Random jumps instead begin at the measured attack
    // position so a jump lands on a hit, not just after it.
    if (randomisedStart && alignmentOffsetSamples != 0)
    {
        first = juce::jlimit(0, validSamples - 1, first + alignmentOffsetSamples);
        last = juce::jlimit(first + 1, validSamples, last + alignmentOffsetSamples);
    }
    const double interval = phraseSamples / static_cast<double>(count);
    const float length = juce::jlimit(0.01f, 1.0f, grainLength.load() + 0.5f * (focused(0, sample) + mod(ModulationDestination::grandadLength)));
    const int duration = juce::jmax(1, static_cast<int>(std::lround(interval * length)));
    const float lo = juce::jlimit(-24.0f, 24.0f, pitchLow.load() + 12.0f * (focused(1, sample) + mod(ModulationDestination::grandadPitchLow)));
    const float hi = juce::jlimit(lo, 24.0f, pitchHigh.load() + 12.0f * (focused(2, sample) + mod(ModulationDestination::grandadPitchHigh)));
    const float semitones = lo + (hi - lo) * randomUnit();
    Voice* target = nullptr;
    for (auto& voice : voices) if (!voice.active) { target = &voice; break; }
    if (target == nullptr) { droppedVoices.fetch_add(1, std::memory_order_relaxed); return; }
    target->active = true; target->source = static_cast<double>(first); target->sourceStart = first; target->sourceEnd = last;
    target->duration = duration; target->age = 0;
    // A full section is a contiguous phrase read, so it needs no envelope dip
    // at the hand-off. Shorter sections use a bounded musical gate ramp.
    target->ramp = length >= 0.999f ? 1 : juce::jlimit(1, juce::jmax(1, duration / 4), static_cast<int>(sampleRate * 0.002));
    // GLEN is a clock-slot gate: it ends this voice early but must never alter
    // source speed.  Pitch is the sole source-increment transform.
    target->increment = static_cast<double>(last - first) / interval
        * std::exp2(static_cast<double>(semitones) / 12.0);
    currentSection = section;
}

float GrandadFxMachine::renderVoices() noexcept
{
    float result = 0.0f; activeVoices = 0;
    for (auto& voice : voices)
    {
        if (!voice.active) continue;
        const int span = voice.sourceEnd - voice.sourceStart;
        while (voice.source >= voice.sourceEnd) voice.source -= span;
        while (voice.source < voice.sourceStart) voice.source += span;
        const int first = static_cast<int>(voice.source);
        const float fraction = static_cast<float>(voice.source - first);
        const int next = first + 1 < voice.sourceEnd ? first + 1 : voice.sourceStart;
        const float source = samples[static_cast<std::size_t>(first)] * (1.0f - fraction) + samples[static_cast<std::size_t>(next)] * fraction;
        const int tail = voice.duration - voice.age;
        const float rampIn = static_cast<float>(juce::jlimit(0, voice.ramp, voice.age)) / voice.ramp;
        const float rampOut = static_cast<float>(juce::jlimit(0, voice.ramp, tail)) / voice.ramp;
        const float envelope = voice.ramp == 1 ? 1.0f : std::sin(0.5f * juce::MathConstants<float>::pi * juce::jmin(rampIn, rampOut));
        result += source * envelope;
        voice.source += voice.increment;
        if (++voice.age >= voice.duration) voice.active = false;
        else ++activeVoices;
    }
    return result;
}

void GrandadFxMachine::processAudioBuffer(juce::AudioBuffer<float>& buffer)
{
    if (!processingEnabled || buffer.getNumSamples() <= 0) return;
    const auto nextSeed = static_cast<std::uint64_t>(seed.load());
    if (appliedSeed != nextSeed) { appliedSeed = nextSeed; randomState = nextSeed; }
    if (timing != nullptr && timing->transportStopped)
    {
        cancelCapture();
        for (auto& voice : voices) voice.active = false;
        activeVoices = 0;
        releaseGain = 0.0f;
        playState.store(static_cast<int>(PlayState::off));
    }
    const bool requestedResume = resumeRequest.load(std::memory_order_acquire) != 0;
    if ((requestedResume || (timing != nullptr && timing->transportStarted))
        && timing != nullptr && timing->transportPlaying
        && desiredPlayback.load(std::memory_order_acquire) != 0 && validSamples > 0)
    {
        playState.store(static_cast<int>(PlayState::queued));
        resumeRequest.store(0, std::memory_order_release);
    }
    nextTimingIndex = 0;
    for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
    {
        while (timing != nullptr && nextTimingIndex < static_cast<int>(timing->tickCount) && timing->ticks[nextTimingIndex].sampleOffset == sample)
            handleTick(timing->ticks[nextTimingIndex++]);
        if (timing != nullptr && timing->transportReset) { cancelCapture(); playState.store(static_cast<int>(PlayState::off)); }
        handleRequests(sample);
        float dry = 0.0f;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) dry += buffer.getSample(channel, sample);
        dry /= juce::jmax(1, buffer.getNumChannels());
        if (getCaptureState() == CaptureState::recording && captureWrite < static_cast<int>(samples.size()))
        {
            const float stored = recordMode.load() == static_cast<int>(RecordMode::overdub) ? samples[static_cast<std::size_t>(captureWrite)] + dry : dry;
            samples[static_cast<std::size_t>(captureWrite)] = std::isfinite(stored) ? stored : 0.0f;
            const int bin = juce::jlimit(0, kWaveBins - 1, captureWrite * kWaveBins / juce::jmax(1, captureExpected));
            captureWaveMin = juce::jmin(captureWaveMin, stored); captureWaveMax = juce::jmax(captureWaveMax, stored);
            if (bin != captureWaveBin || captureWrite + 1 >= captureExpected)
            {
                waveform[static_cast<std::size_t>(captureWaveBin * 2)].store(captureWaveMin);
                waveform[static_cast<std::size_t>(captureWaveBin * 2 + 1)].store(captureWaveMax);
                captureWaveBin = bin; captureWaveMin = captureWaveMax = stored;
            }
            ++captureWrite;
        }
        else if (getCaptureState() == CaptureState::recording)
        {
            captureState.store(static_cast<int>(CaptureState::limit));
            cancelCapture();
        }
        float wet = 0.0f;
        if (getPlayState() == PlayState::playing)
        {
            wet = renderVoices();
            phrasePosition += 1.0;
            const int count = juce::jlimit(1, 128, grainCount.load());
            // A phrase restart owns its first grain.  Launching the final
            // section again at the same sample would overlap it with that
            // fresh start and spoil an otherwise exact neutral loop wrap.
            if (phrasePosition >= phraseSamples)
                startPhrase(sample);
            else while (phrasePosition >= nextGrainSample && nextGrainSample < phraseSamples)
            {
                launchGrain(sample);
                nextGrainSample += phraseSamples / static_cast<double>(count);
            }
        }
        else if (getPlayState() == PlayState::release)
        {
            wet = renderVoices();
            releaseGain -= 1.0f / juce::jmax(1.0f, static_cast<float>(sampleRate * 0.01));
            if (releaseGain <= 0.0f) { releaseGain = 0.0f; playState.store(static_cast<int>(PlayState::off)); }
        }
        const float output = (thru.load() != 0 ? dry : 0.0f) + wet * releaseGain;
        for (int channel = 0; channel < buffer.getNumChannels(); ++channel) buffer.setSample(channel, sample, std::isfinite(output) ? output : 0.0f);
    }
    updateUi();
    timing = nullptr; modulationBlock = nullptr;
}

void GrandadFxMachine::updateUi() noexcept
{
    uiValid.store(validSamples > 0); uiCaptureState.store(captureState.load()); uiPlayState.store(playState.load()); uiActiveVoices.store(activeVoices); uiCurrentSection.store(currentSection); uiDroppedVoices.store(droppedVoices.load(std::memory_order_relaxed));
    uiWriteHead.store(getCaptureState() == CaptureState::recording ? static_cast<float>(captureWrite) / juce::jmax(1, captureExpected) : -1.0f);
    uiPlayHead.store(getPlayState() == PlayState::playing ? static_cast<float>(phrasePosition / juce::jmax(1.0, phraseSamples)) : -1.0f);
}

void GrandadFxMachine::getUiView(UiView& view) const noexcept
{
    view.valid = uiValid.load() != 0; view.captureState = uiCaptureState.load(); view.playState = uiPlayState.load(); view.activeVoices = uiActiveVoices.load(); view.currentSection = uiCurrentSection.load();
    view.writeHead = uiWriteHead.load(); view.playHead = uiPlayHead.load(); view.droppedVoices = uiDroppedVoices.load();
    view.alignmentOffsetSamples = uiAlignmentOffsetSamples.load(); view.alignmentOffsetMilliseconds = uiAlignmentOffsetMilliseconds.load(); view.beatCount = uiBeatCount.load();
    for (int bin = 0; bin < kWaveBins; ++bin) { view.minimum[static_cast<std::size_t>(bin)] = waveform[static_cast<std::size_t>(bin * 2)].load(); view.maximum[static_cast<std::size_t>(bin)] = waveform[static_cast<std::size_t>(bin * 2 + 1)].load(); }
    for (int beat = 0; beat < kMaxBeatMarkers; ++beat) view.beatPositions[static_cast<std::size_t>(beat)] = uiBeatPositions[static_cast<std::size_t>(beat)].load();
}

float GrandadFxMachine::focused(std::size_t index, int sample) const noexcept
{
    if (index >= focusedSlots.size() || modulationBlock == nullptr) return 0.0f;
    const int slot = focusedSlots[index].load();
    return slot >= 0 ? modulationBlock->get(focusDestinationForSlot(static_cast<std::size_t>(slot)), sample) : 0.0f;
}

std::vector<std::vector<UIBox>> GrandadFxMachine::getControlBoxes(const MachineUiContext&) { return getUIBoxes({}); }

std::vector<std::vector<UIBox>> GrandadFxMachine::getUIBoxes(const MachineUiContext&)
{
    std::vector<std::vector<UIBox>> boxes(4, std::vector<UIBox>(8));
    const auto pair = [&boxes](int group, int row, const char* label, UIBox value)
    {
        boxes[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)] = makeLabelCell(label);
        boxes[static_cast<std::size_t>(group * 2)][static_cast<std::size_t>(row)].isDisabled = true;
        value.isDisabled = false; value.focusKey = "grid-" + std::to_string(group * 2 + 1) + "-" + std::to_string(row);
        boxes[static_cast<std::size_t>(group * 2 + 1)][static_cast<std::size_t>(row)] = std::move(value);
    };
    UIBox rec = makeLabelCell(captureName(getCaptureState())); rec.onActivate = [this] { requestRecord(getCaptureState() != CaptureState::armed && getCaptureState() != CaptureState::recording); }; rec.onInsert = [this](double value) { if (std::isfinite(value)) requestRecord(value >= 0.5); };
    pair(0, 0, "REC", std::move(rec)); pair(0, 1, "CAPLEN", integerCell(captureBars, 1, 16));
    UIBox mode = makeLabelCell(recordMode.load() == 0 ? "REPL" : "ODUB"); mode.onActivate = [this] { recordMode.store(recordMode.load() == 0 ? 1 : 0); }; mode.onInsert = [this](double v) { if (std::isfinite(v)) recordMode.store(v >= 0.5 ? 1 : 0); }; pair(0, 2, "MODE", std::move(mode));
    UIBox monitor = makeToggleCell(thru.load() != 0, "OFF", "THRU", [this](int, float) { thru.store(thru.load() == 0 ? 1 : 0); }); monitor.onInsert = [this](double v) { if (std::isfinite(v)) thru.store(v >= 0.5); }; pair(0, 3, "THRU", std::move(monitor));
    UIBox play = makeLabelCell(getPlayState() == PlayState::playing ? "ON" : "PLAY"); play.onActivate = [this] { desiredPlayback.store(1, std::memory_order_release); playRequest.store(1); }; play.onInsert = [this](double v) { if (std::isfinite(v) && v >= 0.5) { desiredPlayback.store(1, std::memory_order_release); playRequest.store(1); } }; pair(0, 4, "PLAY", std::move(play));
    UIBox stop = makeLabelCell("STOP"); stop.onActivate = [this] { desiredPlayback.store(0, std::memory_order_release); stopRequest.store(1); }; stop.onInsert = [this](double v) { if (std::isfinite(v) && v >= 0.5) { desiredPlayback.store(0, std::memory_order_release); stopRequest.store(1); } }; pair(0, 5, "STOP", std::move(stop));
    pair(0, 6, "STATE", makeLabelCell(captureName(getCaptureState())));
    pair(1, 0, "PLAYLEN", integerCell(playBars, 1, 16)); pair(1, 1, "GCNT", integerCell(grainCount, 1, 128));
    const auto fcell = [](std::atomic<float>& value, float low, float high, float step, int decimals) { auto cell = makeAtomicFloatCell(value, step, low, high, decimals); cell.onInsert = [&value, low, high](double v) { if (std::isfinite(v)) value.store(juce::jlimit(low, high, static_cast<float>(v))); }; return cell; };
    pair(1, 2, "GLEN", fcell(grainLength, 0.01f, 1.0f, 0.01f, 2)); pair(1, 3, "PLO", fcell(pitchLow, -24.0f, 24.0f, 1.0f, 0)); pair(1, 4, "PHI", fcell(pitchHigh, -24.0f, 24.0f, 1.0f, 0)); pair(1, 5, "RSTART", fcell(randomStart, 0.0f, 1.0f, 0.01f, 2)); pair(1, 6, "SEED", integerCell(seed, 1, 2147483646));
    pair(1, 7, "VOICE", makeLabelCell(std::to_string(activeVoices)));
    return boxes;
}

void GrandadFxMachine::setFocusedParameterBinding(std::size_t slot, const std::string& key)
{
    if (slot >= kFocusedModulationDestinationCount) return;
    for (auto& bound : focusedSlots) if (bound.load() == static_cast<int>(slot)) bound.store(-1);
    static constexpr std::array<const char*, 4> keys { "grid-3-2", "grid-3-3", "grid-3-4", "grid-3-5" };
    for (std::size_t index = 0; index < keys.size(); ++index) if (key == keys[index]) focusedSlots[index].store(static_cast<int>(slot));
}

bool GrandadFxMachine::supportsFocusedModulation(const std::string& key) const
{
    return key == "grid-3-2" || key == "grid-3-3" || key == "grid-3-4" || key == "grid-3-5";
}

void GrandadFxMachine::resetParameters() noexcept
{
    captureBars.store(4); playBars.store(4); grainCount.store(1); recordMode.store(0); thru.store(1); grainLength.store(1.0f); pitchLow.store(0.0f); pitchHigh.store(0.0f); randomStart.store(0.0f); seed.store(1); desiredPlayback.store(0);
}

void GrandadFxMachine::getStateInformation(juce::MemoryBlock& destData)
{
    auto* root = new juce::DynamicObject(); root->setProperty("version", kStateVersion); root->setProperty("captureBars", captureBars.load()); root->setProperty("playBars", playBars.load()); root->setProperty("grainCount", grainCount.load()); root->setProperty("recordMode", recordMode.load()); root->setProperty("thru", thru.load()); root->setProperty("grainLength", grainLength.load()); root->setProperty("pitchLow", pitchLow.load()); root->setProperty("pitchHigh", pitchHigh.load()); root->setProperty("randomStart", randomStart.load()); root->setProperty("seed", seed.load()); root->setProperty("play", desiredPlayback.load() != 0); writeMachineStateJson(destData, juce::var(root));
}

void GrandadFxMachine::setStateInformation(const void* data, int sizeInBytes)
{
    // Captured audio is deliberately transient: loading any project/state
    // restores controls but cannot resurrect a stale phrase buffer.
    validSamples = validTicks = 0;
    clearTransientState();
    resetParameters(); const auto parsed = parseMachineStateJson(data, sizeInBytes); if (parsed.isVoid()) return;
    captureBars.store(getIntProperty(parsed, "captureBars", 4, 1, 16)); playBars.store(getIntProperty(parsed, "playBars", 4, 1, 16)); grainCount.store(getIntProperty(parsed, "grainCount", 1, 1, 128)); recordMode.store(getIntProperty(parsed, "recordMode", 0, 0, 1)); thru.store(getBoolProperty(parsed, "thru", true)); grainLength.store(getFloatProperty(parsed, "grainLength", 1.0f, 0.01f, 1.0f)); pitchLow.store(getFloatProperty(parsed, "pitchLow", 0.0f, -24.0f, 24.0f)); pitchHigh.store(getFloatProperty(parsed, "pitchHigh", 0.0f, -24.0f, 24.0f)); randomStart.store(getFloatProperty(parsed, "randomStart", 0.0f, 0.0f, 1.0f)); seed.store(getIntProperty(parsed, "seed", 1, 1, 2147483646)); desiredPlayback.store(getBoolProperty(parsed, "play", false) ? 1 : 0);
}
