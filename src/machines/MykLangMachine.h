#pragma once

#include <atomic>
#include <vector>

#include <JuceHeader.h>

#include "MachineInterface.h"

/**
    Minimal, deliberately silent machine used as a small, complete example of
    the stack-machine contract. LANG owns editable state and a UI, but does
    not generate or transform audio yet.
*/
class MykLangMachine final : public MachineInterface
{
public:
    /** Creates LANG with its example amount at 0.5 and enabled. */
    MykLangMachine() = default;

    /** Accepts the host format; no DSP resources are needed by this example. */
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    /** Releases future realtime resources; currently a no-op. */
    void releaseResources() override;
    /** Leaves the stack buffer and MIDI unchanged because LANG has no DSP yet. */
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) override;

    /** Builds the visible two-parameter machine page: AMT and ON. */
    std::vector<std::vector<UIBox>> getUIBoxes(const MachineUiContext&) override;
    /** Returns the same fixed controls for MCP/control-service discovery. */
    std::vector<std::vector<UIBox>> getControlBoxes(const MachineUiContext&) override;

    /** Declines note handling until LANG gains an actual musical behaviour. */
    bool handleIncomingNote(unsigned short note, unsigned short velocity,
                            unsigned short durationTicks, MachineNoteEvent& outEvent) override;

    /** Serialises the example parameters in a versioned JSON machine blob. */
    void getStateInformation(juce::MemoryBlock& destData) override;
    /** Restores validated example parameters, tolerating absent or malformed state. */
    void setStateInformation(const void* data, int sizeInBytes) override;

    /** presume this is called prior to processblock to pass us notes we will
    get. Not clear why don't just process block notes directly but I think it is because notes are handled differenty
    in tracker machine world!  */
    void scheduleBlockNotes(const std::vector<MachineScheduledNote>& notes) override;

private:
    /** Demonstration continuous parameter shown by AMT; it intentionally has no DSP use. */
    std::atomic<float> exampleAmount { 0.5f };
    /** Demonstration toggle shown by ON; it intentionally has no DSP use. */
    std::atomic<int> exampleEnabled { 1 };
    /** to store notes sent for processing */
    const std::vector<MachineScheduledNote>* scheduledBlockNotes = nullptr;

};
