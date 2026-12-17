#include "MykLangMachine.h"

#include <cmath>

#include "MachineStateCodec.h"
#include "MachineUi.h"

namespace
{
constexpr int kStateVersion = 1;
}

void MykLangMachine::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    juce::ignoreUnused(sampleRate, samplesPerBlock);
    DBG("MykLangMachine::prepareToPlay  ");

}

void MykLangMachine::releaseResources()
{
}

void MykLangMachine::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ignoreUnused(buffer, midi);
}

std::vector<std::vector<UIBox>> MykLangMachine::getUIBoxes(const MachineUiContext&)
{
    std::vector<std::vector<UIBox>> boxes(2, std::vector<UIBox>(2));

    boxes[0][0] = makeLabelCell("AMT");
    boxes[0][0].isDisabled = true;
    auto amount = makeAtomicFloatCell(exampleAmount, 0.01f, 0.0f, 1.0f, 2);
    amount.focusKey = "grid-1-0";
    amount.onInsert = [this](double value)
    {
        if (std::isfinite(value))
            exampleAmount.store(juce::jlimit(0.0f, 1.0f, static_cast<float>(value)), std::memory_order_relaxed);
    };
    boxes[1][0] = std::move(amount);

    boxes[0][1] = makeLabelCell("ON");
    boxes[0][1].isDisabled = true;
    auto enabled = makeToggleCell(exampleEnabled.load(std::memory_order_relaxed) != 0, "OFF", "ON",
        [this](int, float)
        {
            exampleEnabled.store(exampleEnabled.load(std::memory_order_relaxed) == 0 ? 1 : 0,
                                 std::memory_order_relaxed);
        });
    enabled.focusKey = "grid-1-1";
    enabled.onInsert = [this](double value)
    {
        if (std::isfinite(value))
            exampleEnabled.store(value >= 0.5 ? 1 : 0, std::memory_order_relaxed);
    };
    boxes[1][1] = std::move(enabled);

    return boxes;
}

std::vector<std::vector<UIBox>> MykLangMachine::getControlBoxes(const MachineUiContext& context)
{
    return getUIBoxes(context);
}

bool MykLangMachine::handleIncomingNote(unsigned short note, unsigned short velocity,
                                        unsigned short durationTicks, MachineNoteEvent& outEvent)
{
    juce::ignoreUnused(note, velocity, durationTicks, outEvent);
    DBG("got a note " << note);
    return false;
}


void MykLangMachine::scheduleBlockNotes(const std::vector<MachineScheduledNote>& notes)
{
    
    DBG("MykLangMachine::scheduleBlockNotes: got notes " << notes.size());
    scheduledBlockNotes = &notes;
}

void MykLangMachine::getStateInformation(juce::MemoryBlock& destData)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("version", kStateVersion);
    root->setProperty("amount", exampleAmount.load(std::memory_order_relaxed));
    root->setProperty("enabled", exampleEnabled.load(std::memory_order_relaxed) != 0);
    writeMachineStateJson(destData, juce::var(root));
}

void MykLangMachine::setStateInformation(const void* data, int sizeInBytes)
{
    exampleAmount.store(0.5f, std::memory_order_relaxed);
    exampleEnabled.store(1, std::memory_order_relaxed);
    const auto state = parseMachineStateJson(data, sizeInBytes);
    if (state.isVoid())
        return;
    exampleAmount.store(getFloatProperty(state, "amount", 0.5f, 0.0f, 1.0f), std::memory_order_relaxed);
    exampleEnabled.store(getBoolProperty(state, "enabled", true) ? 1 : 0, std::memory_order_relaxed);
}


