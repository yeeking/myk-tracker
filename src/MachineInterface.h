#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "UIBox.h"
#include "ModulationTypes.h"

namespace juce
{
template <typename T>
class AudioBuffer;
class MidiBuffer;
class MemoryBlock;
class var;
}

struct MachineUiContext
{
    /** True when the machine should avoid entering note-learn style modes. */
    bool disableLearning = false;
};

struct MachineNoteEvent
{
    /** MIDI note number emitted by the machine. */
    unsigned short note = 0;
    /** MIDI velocity emitted by the machine. */
    unsigned short velocity = 0;
    /** Note duration in tracker ticks. */
    double durationTicks = 0.0;
};

/** A sequencer-scheduled note delivered for the current block. */
struct MachineScheduledNote
{
    /** Offset in samples from the start of the current block. */
    int sampleOffset = 0;
    /** MIDI note number to trigger. */
    unsigned short note = 0;
    /** MIDI velocity to trigger with. */
    unsigned short velocity = 0;
    /** Note duration in tracker ticks. */
    double durationTicks = 0.0;
    /** Explicit release for a held computer-keyboard audition. */
    bool isNoteOff = false;
};

// Interface for stack instruments and audio processors.
class MachineInterface
{
public:
    /** Virtual destructor for machine polymorphism. */
    virtual ~MachineInterface() = default;

    /** Prepares the machine for realtime playback. */
    virtual void prepareToPlay(double sampleRate, int samplesPerBlock) = 0;
    /** Releases any realtime playback resources. */
    virtual void releaseResources() = 0;
    /** Clears sample-rate-dependent transient DSP state. */
    virtual void clearTransientState() {}
    /** Processes audio and/or MIDI for the current block. */
    virtual void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) = 0;

    /** Builds the machine editor cells shown on the machine page. */
    virtual std::vector<std::vector<UIBox>> getUIBoxes(const MachineUiContext& context) = 0;
    /** Builds the complete logical control surface used by remote clients.
        Most machines share their visible grid; a banked UI can override this
        to retain stable, complete control discovery. */
    virtual std::vector<std::vector<UIBox>> getControlBoxes(const MachineUiContext& context)
    {
        return getUIBoxes(context);
    }

    /** Handles an incoming sequencer note event. */
    virtual bool handleIncomingNote(unsigned short note,
                                    unsigned short velocity,
                                    unsigned short durationTicks,
                                    MachineNoteEvent& outEvent) = 0;
    /** Handles a single tracker clock tick and optionally emits a note event. */
    virtual bool handleClockTick(MachineNoteEvent& outEvent)
    {
        (void)outEvent;
        return false;
    }
    /** Handles a clock tick that may emit multiple note events. */
    virtual bool handleClockTickBatch(std::vector<MachineNoteEvent>& outEvents)
    {
        MachineNoteEvent outEvent;
        if (!handleClockTick(outEvent))
            return false;
        outEvents.push_back(outEvent);
        return true;
    }

    /** Delivers sequencer note events scheduled within the current block. */
    virtual void scheduleBlockNotes(const std::vector<MachineScheduledNote>& notes) { (void)notes; }
    /** Updates the duration of a tracker tick in seconds. */
    virtual void setSecondsPerTick(double secondsPerTick) { (void)secondsPerTick; }
    /** Silences any currently playing notes or tails. */
    virtual void allNotesOff() {}
    /** Applies a learned MIDI note value to the current UI target. */
    virtual void applyLearnedNote(int midiNote) { (void)midiNote; }
    /** Adds a machine-specific entry, such as a sampler slot or read head. */
    virtual void addEntry() {}
    /** Removes a machine-specific entry by index. */
    virtual void removeEntry(int entryIndex) { (void)entryIndex; }
    /** Dismisses transient UI such as file browsers or popups. */
    virtual bool dismissTransientUi() { return false; }
    /** Notifies the machine that the editor cursor moved within its UI. */
    virtual void onCursorMoved(int row, int col) { (void)row; (void)col; }
    /** Lets the machine consume left-navigation when needed. */
    virtual bool navigateLeft() { return false; }
    /** Lets a wide machine editor consume right-navigation when needed. */
    virtual bool navigateRight() { return false; }
    /** Cycles a machine-local visual panel. Returns true when changed. */
    virtual bool cycleUiPanel(int direction) { (void)direction; return false; }
    /** Optional preferred cursor coordinate after a visual panel change. */
    virtual std::optional<std::pair<int, int>> consumePreferredCursorPosition()
    {
        return std::nullopt;
    }
    /** Gives an instrument the current stack modulation signals. Audio-thread only. */
    virtual void setModulationBlock(const ModulationBlockView* block) { (void)block; }
    /** Supplies tracker boundaries and transport edges for the current block. */
    virtual void setBlockTiming(const MachineBlockTimingView* timing) { (void)timing; }
    /** Supplies tonal notes actually dispatched to this machine's stack. */
    virtual void scheduleObservedNotes(const std::vector<ObservedStackNote>& notes) { (void)notes; }
    /** Notifies effects when stack processing is bypassed or restored. */
    virtual void setProcessingEnabled(bool enabled) { (void)enabled; }
    /** Binds a song-level focus slot to a machine-owned stable control key.
        Called off the audio thread; machines retain only numeric bindings. */
    virtual void setFocusedParameterBinding(std::size_t slot, const std::string& key)
    { (void)slot; (void)key; }
    /** Whether this stable control key has an audio-safe modulation binding. */
    virtual bool supportsFocusedModulation(const std::string& key) const
    { (void)key; return false; }
    /** Passes printable text input to the machine. */
    virtual bool handleTextInput(char character) { (void)character; return false; }
    /** Passes backspace text input to the machine. */
    virtual bool handleTextBackspace() { return false; }
    /** Indicates that the machine wants exclusive keyboard input. */
    virtual bool wantsExclusiveKeyboardInput() const { return false; }
    /** Requests a note transposition at the current machine UI cell. */
    virtual bool shiftNoteAtCell(int row, int col, int semitones) { (void)row; (void)col; (void)semitones; return false; }
    /** Requests clearing the current machine UI cell. */
    virtual bool clearCell(int row, int col) { (void)row; (void)col; return false; }
    /** Requests a preferred cursor row after the machine UI changes. */
    virtual int consumePreferredCursorRow(const std::vector<std::vector<UIBox>>& cells)
    {
        (void)cells;
        return -1;
    }

    /** Serialises the machine state. */
    virtual void getStateInformation(juce::MemoryBlock& destData) = 0;
    /** Restores the machine state. */
    virtual void setStateInformation(const void* data, int sizeInBytes) = 0;
};
