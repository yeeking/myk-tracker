#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <vector>

#include <JuceHeader.h>

#include "AudioEffectMachine.h"

/** GRANDAD is a bar-locked live overdub granular looper.  It owns one
    preallocated mono phrase buffer; the audio callback is its sole writer. */
class GrandadFxMachine final : public AudioEffectMachine
{
public:
    enum class CaptureState : int { empty, armed, recording, ready, limit };
    enum class PlayState : int { off, queued, playing, release };
    enum class RecordMode : int { replace, overdub };

    static constexpr int kWaveBins = 256;
    static constexpr int kMaxBars = 16;
    static constexpr int kMaxGrains = 64;

    struct UiView
    {
        bool valid = false;
        int captureState = 0, playState = 0, activeVoices = 0, currentSection = -1;
        int alignmentOffsetSamples = 0, alignmentOffsetMilliseconds = 0, beatCount = 0;
        std::uint64_t droppedVoices = 0;
        float writeHead = -1.0f, playHead = -1.0f;
        std::array<float, kWaveBins> minimum {}, maximum {};
        std::array<float, kMaxBars * 4 + 1> beatPositions {};
    };

    GrandadFxMachine();
    void clearTransientState() override;
    void processAudioBuffer(juce::AudioBuffer<float>& buffer) override;
    std::vector<std::vector<UIBox>> getUIBoxes(const MachineUiContext&) override;
    std::vector<std::vector<UIBox>> getControlBoxes(const MachineUiContext&) override;
    void setSecondsPerTick(double seconds) override;
    void setModulationBlock(const ModulationBlockView* block) override { modulationBlock = block; }
    void setBlockTiming(const MachineBlockTimingView* view) override { timing = view; }
    void setProcessingEnabled(bool enabled) override;
    void allNotesOff() override;
    void setFocusedParameterBinding(std::size_t slot, const std::string& key) override;
    bool supportsFocusedModulation(const std::string& key) const override;
    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    CaptureState getCaptureState() const noexcept { return static_cast<CaptureState>(captureState.load()); }
    PlayState getPlayState() const noexcept { return static_cast<PlayState>(playState.load()); }
    void getUiView(UiView& view) const noexcept;

protected:
    void prepareDsp(double sampleRate, int samplesPerBlock) override;

private:
    static constexpr int kBufferSeconds = 32;
    static constexpr int kTicksPerBar = 32;
    static constexpr int kMaxTicks = kMaxBars * kTicksPerBar + 1;
    static constexpr int kMaxBeatMarkers = kMaxBars * 4 + 1;

    struct Voice
    {
        bool active = false;
        double source = 0.0, increment = 1.0;
        int sourceStart = 0, sourceEnd = 1, age = 0, duration = 1, ramp = 1;
    };

    std::vector<float> samples;
    std::array<int, kMaxTicks> captureTicks {};
    std::array<Voice, kMaxGrains> voices {};
    std::array<std::atomic<float>, kWaveBins * 2> waveform {};
    std::array<int, kMaxBars * 4> alignmentOffsets {};
    std::array<float, kMaxBars * 4> alignmentStrengths {};
    std::array<std::atomic<int>, 4> focusedSlots {};
    const ModulationBlockView* modulationBlock = nullptr;
    const MachineBlockTimingView* timing = nullptr;
    double sampleRate = 44100.0, secondsPerTick = 60.0 / (120.0 * 8.0);
    long captureStartTick = 0, captureEndTick = 0;
    int captureWrite = 0, captureExpected = 0, captureTickCount = 0;
    int validSamples = 0, validTicks = 0, activeVoices = 0, currentSection = -1;
    int alignmentCandidateCount = 0, alignmentOffsetSamples = 0;
    std::atomic<std::uint64_t> droppedVoices { 0 };
    int nextTimingIndex = 0, captureWaveBin = 0;
    float captureWaveMin = 1.0f, captureWaveMax = -1.0f, releaseGain = 0.0f;
    double phraseSamples = 0.0, nextGrainSample = 0.0, phrasePosition = 0.0;
    std::uint64_t randomState = 1, appliedSeed = 0;
    bool processingEnabled = false;

    std::atomic<int> captureState { static_cast<int>(CaptureState::empty) };
    std::atomic<int> playState { static_cast<int>(PlayState::off) };
    std::atomic<int> recordRequest { 0 }, playRequest { 0 }, stopRequest { 0 }, resumeRequest { 0 };
    // Kept independently from PlayState so a transport/slot stop can silence
    // the phrase without forgetting that the performer wants it running.
    std::atomic<int> desiredPlayback { 0 };
    std::atomic<int> captureBars { 4 }, playBars { 4 }, grainCount { 1 };
    std::atomic<int> recordMode { static_cast<int>(RecordMode::replace) }, thru { 1 }, seed { 1 };
    std::atomic<float> grainLength { 1.0f }, pitchLow { 0.0f }, pitchHigh { 0.0f }, randomStart { 0.0f };
    std::atomic<int> uiValid { 0 }, uiCaptureState { 0 }, uiPlayState { 0 }, uiActiveVoices { 0 }, uiCurrentSection { -1 };
    std::atomic<int> uiAlignmentOffsetSamples { 0 }, uiAlignmentOffsetMilliseconds { 0 }, uiBeatCount { 0 };
    std::atomic<std::uint64_t> uiDroppedVoices { 0 };
    std::atomic<float> uiWriteHead { -1.0f }, uiPlayHead { -1.0f };
    std::array<std::atomic<float>, kMaxBeatMarkers> uiBeatPositions {};

    void requestRecord(bool enabled) noexcept;
    void beginCapture(long tick) noexcept;
    void finishCapture() noexcept;
    void measureBeatAlignment(int captureTickIndex) noexcept;
    void finalizeBeatAlignment() noexcept;
    void publishBeatGrid() noexcept;
    void cancelCapture() noexcept;
    void handleTick(const ModulationClockTick& tick) noexcept;
    void handleRequests(int sample) noexcept;
    void startPhrase(int sample) noexcept;
    void launchGrain(int sample) noexcept;
    float renderVoices() noexcept;
    int sampleAtCaptureTick(double tick) const noexcept;
    void updateUi() noexcept;
    std::uint32_t randomU32() noexcept;
    float randomUnit() noexcept;
    void resetParameters() noexcept;
    float focused(std::size_t index, int sample) const noexcept;
};
