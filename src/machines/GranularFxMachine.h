#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include <JuceHeader.h>

#include "AudioEffectMachine.h"

/** CHOP: a quantised, double-buffered mono capture and granular effect. */
class GranularFxMachine final : public AudioEffectMachine
{
public:
    enum class CaptureState : int { empty, armed, recording, ready, busy, limit };
    enum class PlaybackState : int { off, queued, playing, release };
    enum class Mode : int { tape, stretch, cloud };
    enum class Selection : int { linear, random, reverse, pingPong, hold };
    enum class Window : int { edge, hann, gaussian };
    enum class HarmonyMode : int { original, octave, interval, follow, match, transpose };
    enum class RestMode : int { hold, original };

    GranularFxMachine();

    void clearTransientState() override;
    void processAudioBuffer(juce::AudioBuffer<float>& buffer) override;
    std::vector<std::vector<UIBox>> getUIBoxes(const MachineUiContext&) override;
    std::vector<std::vector<UIBox>> getControlBoxes(const MachineUiContext&) override;
    bool cycleUiPanel(int direction) override;
    std::optional<std::pair<int, int>> consumePreferredCursorPosition() override;

    void setSecondsPerTick(double seconds) override;
    void setModulationBlock(const ModulationBlockView* block) override { modulationBlock = block; }
    void setBlockTiming(const MachineBlockTimingView* view) override { timing = view; }
    void scheduleObservedNotes(const std::vector<ObservedStackNote>& notes) override { observedNotes = &notes; }
    void setProcessingEnabled(bool enabled) override;
    void allNotesOff() override;

    void setFocusedParameterBinding(std::size_t slot, const std::string& key) override;
    bool supportsFocusedModulation(const std::string& key) const override;

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    CaptureState getCaptureState() const noexcept { return static_cast<CaptureState>(captureState.load()); }
    PlaybackState getPlaybackState() const noexcept { return static_cast<PlaybackState>(playbackState.load()); }
    float getCaptureProgress() const noexcept { return captureProgress.load(); }
    float getPlaybackProgress() const noexcept { return playbackProgress.load(); }
    float getScanSnapshot() const noexcept { return scanSnapshot.load(); }
    std::uint16_t getRecordedMaskSnapshot() const noexcept { return recordedMaskSnapshot.load(); }
    std::uint16_t getTargetMaskSnapshot() const noexcept { return targetMaskSnapshot.load(); }
    int getTransposeSnapshot() const noexcept { return transposeSnapshot.load(); }
    int getFallbackStatus() const noexcept { return fallbackStatus.load(); }
    int getSelectedCandidate() const noexcept { return selectedCandidate; }
    int getSelectedRegionTranspose() const noexcept { return selectedRegionTranspose; }
    static constexpr int kUiWaveBins = 256;
    static constexpr int kUiVoiceGroups = 8;
    /** A copyable, atomic-backed display view.  It deliberately contains no
        pointers into the capture banks, so the message thread never races DSP. */
    struct UiBankView
    {
        bool valid = false;
        int role = 0; // EMPTY, REC, PLAY, OLD, READY
        float recorded = 0.0f;
        float playhead = -1.0f;
        int regionCount = 0, selectedRegion = -1;
        std::array<float, kUiWaveBins> minimum {}, maximum {};
        std::array<float, 64> regionStart {}, regionEnd {};
    };
    void getUiBankView(int bank, UiBankView& destination) const noexcept;
    void getUiVoiceGroups(std::array<int, kUiVoiceGroups>& destination) const noexcept;
    int getActiveVoiceCount() const noexcept { return activeVoiceCount.load(); }
    std::uint64_t getDroppedVoiceCount() const noexcept { return droppedVoices.load(); }

protected:
    void prepareDsp(double sampleRate, int samplesPerBlock) override;

private:
    static constexpr int kBankSeconds = 16;
    static constexpr int kMaxTicks = 8192;
    static constexpr int kMaxSegments = 4096;
    static constexpr int kMaxCandidates = 256;
    static constexpr int kMaxVoices = 64;
    static constexpr int kWaveBins = kUiWaveBins;

    struct NoteSegment { int start = 0, end = 0; std::uint16_t mask = 0; bool known = true; };
    struct Candidate { int start = 0, end = 0; std::uint16_t mask = 0; int stableOrder = 0; };
    struct Bank
    {
        std::vector<float> samples;
        std::array<int, kMaxTicks> tickOffsets {};
        std::array<NoteSegment, kMaxSegments> segments {};
        std::array<Candidate, kMaxCandidates> candidates {};
        int length = 0, tickCount = 0, tickSpan = 0, segmentCount = 0, candidateCount = 0;
        std::uint64_t generation = 0;
        bool valid = false;
    };
    struct Voice
    {
        bool active = false;
        int bank = 0;
        std::uint64_t generation = 0;
        double position = 0.0, increment = 1.0;
        int age = 0, duration = 1, regionStart = 0, regionEnd = 1;
        float gain = 1.0f;
        Window window = Window::hann;
        /** SMEAR EDGE-to-HANN blend, latched at grain birth (0 for other windows). */
        float windowBlend = 0.0f;
    };

    std::array<Bank, 2> banks;
    std::array<Voice, kMaxVoices> voices {};
    std::array<int, kMaxVoices> activeVoiceIndices {};
    int activeCount = 0;
    std::array<int, 128> heldNoteCounts {};
    std::uint16_t currentMask = 0, lastNonEmptyMask = 0;

    std::array<std::atomic<int>, 19> focusedSlots {};
    const ModulationBlockView* modulationBlock = nullptr;
    const MachineBlockTimingView* timing = nullptr;
    const std::vector<ObservedStackNote>* observedNotes = nullptr;
    double currentSampleRate = 44100.0, secondsPerTick = 60.0 / (120.0 * 8.0);
    int preparedBlockSize = 0, captureBank = -1, playbackBank = -1;
    int captureWrite = 0, captureExpectedSamples = 1, captureWaveBin = 0, captureStartTick = 0, captureEndTick = 0;
    float captureWaveMin = 1.0f, captureWaveMax = -1.0f;
    int nextTimingIndex = 0, nextNoteIndex = 0;
    /** Fractional virtual source tick phase (0..tickSpan) for tape and scan. */
    double tapePosition = 0.0, grainScanPhase = 0.0, grainPhase = 0.0;
    float releaseGain = 0.0f, fineSpeedSmoothed = 1.0f;
    /** Raw-sample cursor used only by the transparent CHOP=1 TAPE home loop. */
    double neutralSamplePosition = 0.0;
    int pingDirection = 1, selectedCandidate = 0, appliedChopCount = 0;
    /** Old generation crossfading out (10 ms) and previous tape region. */
    int crossfadeBank = -1, fadeTapeCandidate = -1, lastTapeCandidate = -1;
    float bankMix = 1.0f, regionMix = 0.0f;
    bool playRetrigger = false;
    /** ~20 ms smoothed performance macros: SMEAR, SHIM, HARM, SCAT, FLOW. */
    std::array<float, 5> macroSmoothed {};
    /** Harmony selection latch: transposition of the selected region. */
    int selectedRegionTranspose = 0, lastHarmonyCandidate = -1;
    std::array<float, kMaxCandidates> nearBestScore {};
    std::array<int, kMaxCandidates> nearBestShift {};
    std::uint64_t nextGeneration = 1, randomState = 0x9e3779b97f4a7c15ULL;
    /** Last SEED value applied to randomState; audio thread only. */
    std::uint64_t appliedSeed = 0;
    bool processingEnabled = false, freezeHigh = false;

    std::atomic<int> captureState { static_cast<int>(CaptureState::empty) };
    std::atomic<int> playbackState { static_cast<int>(PlaybackState::off) };
    std::atomic<int> captureRequest { 0 }, playDesired { 0 }, freeze { 0 }, thru { 1 };
    /** Message-thread performance gestures consumed once by the audio thread. */
    std::atomic<int> nextRequest { 0 }, triggerRequest { 0 }, retriggerRequest { 0 }, playRequest { 0 }, stopRequest { 0 }, resetRequest { 0 };
    std::atomic<int> recordLength { 4 }, quantiseTicks { 8 }, chopCount { 1 };
    std::atomic<int> mode { static_cast<int>(Mode::tape) }, selection { static_cast<int>(Selection::linear) };
    std::atomic<int> densitySync { 1 }, grainCount { 4 }, grainLengthRelative { 1 }, window { static_cast<int>(Window::hann) };
    std::atomic<int> harmonyMode { static_cast<int>(HarmonyMode::original) }, restMode { static_cast<int>(RestMode::hold) };
    std::atomic<int> strictHarmony { 0 }, seed { 1 };
    std::array<std::atomic<int>, 5> intervals;
    std::atomic<float> speed { 1.0f }, fineSpeed { 1.0f };
    std::atomic<float> start { 0.0f }, end { 1.0f }, position { 0.0f }, pitch { 0.0f };
    /** REL grain length is measured in mean hops; >1 gives a continuous default overlap. */
    std::atomic<float> densityRate { 8.0f }, grainLength { 1.25f }, grainMs { 80.0f };
    std::atomic<float> spread { 0.0f }, jitter { 0.0f }, detune { 0.0f };
    std::atomic<float> smear { 0.0f }, shimmer { 0.0f }, harmony { 0.0f }, scatter { 0.0f }, flow { 0.0f };

    std::atomic<int> activeVoiceCount { 0 };
    std::atomic<std::uint64_t> droppedVoices { 0 };
    std::atomic<float> captureProgress { 0.0f }, playbackProgress { 0.0f }, scanSnapshot { 0.0f };
    std::array<std::array<std::atomic<float>, kWaveBins * 2>, 2> waveformSnapshots {};
    std::array<std::atomic<int>, 2> uiBankRole {}, uiBankRegionCount {}, uiBankSelectedRegion {};
    std::array<std::atomic<float>, 2> uiBankRecorded {}, uiBankPlayhead {};
    std::array<std::array<std::atomic<float>, 64 * 2>, 2> uiRegions {};
    std::array<std::atomic<int>, kUiVoiceGroups> uiVoiceGroups {};
    std::atomic<std::uint16_t> recordedMaskSnapshot { 0 }, targetMaskSnapshot { 0 };
    std::atomic<int> transposeSnapshot { 0 }, fallbackStatus { 0 };
    std::atomic<int> uiBank { 0 };
    std::optional<std::pair<int, int>> preferredCursor;

    void requestCapture(bool requested) noexcept;
    void beginCapture(long tick) noexcept;
    void finishCapture() noexcept;
    void cancelPendingAndRelease() noexcept;
    void invalidateAudio() noexcept;
    void applyNoteEvent(const ObservedStackNote& event, int sampleOffset) noexcept;
    void addSegment(Bank& bank, int offset, std::uint16_t mask) noexcept;
    void buildCandidates(Bank& bank) noexcept;
    void handleBoundary(const ModulationClockTick& tick) noexcept;
    void handleActions(int sample) noexcept;
    void chooseNextRegion() noexcept;
    /** SCORED region selection for MATCH/TRANS; false falls back to ordinary. */
    bool selectHarmonicRegion(const Bank& bank) noexcept;
    /** Macro-free base birth rate (before the SMEAR mapping). */
    float baseBirthRate(int sample, int regionLengthSamples) const noexcept;
    /** Current births/second at the given sample, for the given region length. */
    float birthRate(int sample, int regionLengthSamples) const noexcept;
    void spawnGrain(int sample) noexcept;
    float renderTape(int sample) noexcept;
    float renderGrains(int sample) noexcept;
    /** Stateless tape read at a phase, for the generation crossfade. */
    float readTapePosition(int bankIndex, int candidateIndex, double phase) const noexcept;
    float readCubic(const Bank& bank, double position, int regionStart, int regionEnd) const noexcept;
    /** Converts a fractional source tick to a sample offset via the tick map. */
    double tickToSample(const Bank& bank, double ticks) const noexcept;
    int harmonyTransposeFor(HarmonyMode policy, const Candidate& candidate) noexcept;
    /** Spec 5.3 score; rotation is the applied pitch-class shift, latchShift the latched k. */
    float scoreCandidate(const Candidate& candidate, int rotation, int latchShift) const noexcept;
    float focused(std::size_t parameter, int sample) const noexcept;
    float continuous(ModulationDestination destination, std::size_t parameter, int sample) const noexcept;
    void publishWaveform(const Bank& bank) noexcept;
    void publishUiState() noexcept;
    void rebuildCandidatesIfNeeded() noexcept;
    void restoreHomeLoopOnAudioThread() noexcept;
    bool isNeutralTapeLoop() const noexcept;
    void resetParameters() noexcept;
    std::uint32_t randomU32() noexcept;
    float randomBipolar() noexcept;
    std::vector<std::vector<UIBox>> buildControlGrid(bool complete);
};
