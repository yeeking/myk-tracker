// CommandRegistry.cpp
#include "SequencerCommands.h"
#include <algorithm>
#include <stdexcept>
#include <iostream>
#include <assert.h>
#include "MachineUtilsAbs.h"
#include "Sequencer.h"

// Constructor definitions
Parameter::Parameter(){}
Parameter::Parameter(const std::string& _name, const std::string& _shortName, double _min, double _max, double _step, double _defaultValue, int _stepCol, int _dps)
    : name(_name), shortName(_shortName), min(_min), max(_max), step(_step), defaultValue(_defaultValue), stepCol{_stepCol}, decPlaces{_dps} {}

Command::Command(const std::string& _name, const std::string& _shortName, const std::string& _description, const std::vector<Parameter>& _parameters,
                 int _noteEditGoesToParam, int _numberEditGoesToParam, int _lengthEditGoesToParam,
                 std::function<void(std::vector<double>*, const SequenceReadOnly*)> _execute)
    : name(_name), shortName(_shortName), description(_description), parameters(_parameters), 
    noteEditGoesToParam{_noteEditGoesToParam}, numberEditGoesToParam{_numberEditGoesToParam}, lengthEditGoesToParam{_lengthEditGoesToParam}, execute(std::move(_execute)) {}


// namespaced global vars used in the command processing lambdas
// for speed / avoiding passing around objects too much
// since they are placed in this CPP file, they are not visible
// elsewhere. So the CommandProcessor class provides static functions that call on this data
// its like a lazy man's singleton 
namespace CommandData {
    // this is for string based access to commands
    std::unordered_map<std::string, Command> commands;
    // this is for fast double-based access to commands
    // when the double is stored in the Step data
    std::unordered_map<double, Command> commandsDouble;
    MachineUtilsAbs* machineUtils = nullptr;
    // the clock is externally created but 
    // we need access to it for 
    // some of the lambdas
    ClockAbs* masterClock = nullptr;
}

unsigned short playbackNote(const std::vector<double>& stepData,
                            const SequenceReadOnly* sequenceContext)
{
    const auto sourceNote = stepData[Step::noteInd];
    const auto offset = sequenceContext != nullptr ? sequenceContext->noteTransposeSemitones : 0;
    return static_cast<unsigned short>(std::clamp(static_cast<int>(sourceNote) + offset, 0, 127));
}


void CommandProcessor::assignMasterClock(ClockAbs* masterClock)
{
    CommandData::masterClock = masterClock;
}

std::string CommandProcessor::describeStepNote(const SequenceReadOnly* sequenceContext, double noteValue)
{
    if (sequenceContext == nullptr || CommandData::machineUtils == nullptr)
        return "----";

    const int midiNote = static_cast<int>(noteValue);
    if (midiNote <= 0)
        return "----";

    return CommandData::machineUtils->describeStepNote(
        static_cast<CommandType>(static_cast<std::size_t>(sequenceContext->machineType)),
        static_cast<unsigned short>(sequenceContext->machineId),
        static_cast<unsigned short>(midiNote));
}


/** get the commands ready and verify they have the data they need
*/
void CommandProcessor::initialiseCommands() {

    assert(CommandData::masterClock != nullptr);
    assert(CommandData::machineUtils != nullptr);
    
    const auto sendSequenceNote = [] (CommandType type, std::vector<double>* stepData,
                                      const SequenceReadOnly* context)
    {
        const auto mode = context->noteLengthMode;
        const bool shortened = mode != SequenceReadOnly::NoteLengthMode::off;
        const double duration = mode == SequenceReadOnly::NoteLengthMode::half ? 0.5
            : mode == SequenceReadOnly::NoteLengthMode::quarter ? 0.25
            : (*stepData)[Step::lengthInd];
        CommandData::machineUtils->sendTimedMessageToMachine(
            type, static_cast<unsigned short>(context->machineId), playbackNote(*stepData, context),
            static_cast<unsigned short>((*stepData)[Step::velInd]), duration, shortened);
    };
    // get a MIDI link going
    Command midiNote{
            "MIDINote", "Midi", "Plays a MIDI note",
              // long, short, min, max, step,default
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd), 
              Parameter("Vel", "V", 0, 127, 4, 64, Step::velInd), 
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
              
            Step::noteInd, // int noteEditGoesToParam;
            Step::velInd, // int numberEditGoesToParam;
            Step::lengthInd, // int lengthEditGoesToParam;  
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);// need +1 params as we also get sent the cmd index as a param
                assert(sequenceContext != nullptr);
                if ((*stepData)[Step::noteInd] > 0) {// there is a valid note
                    sendSequenceNote(static_cast<CommandType>(static_cast<std::size_t>(sequenceContext->machineType)), stepData, sequenceContext);
                }
                
            }
    };
    Command logCommand{
            "Log", "Log", "Prints step data to the console",
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd), 
              Parameter("Vel", "V", 0, 127, 4, 64, Step::velInd), 
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                std::cout << "Log command: machineId=" << sequenceContext->machineId << " stepData=[";
                for (std::size_t i = 0; i < stepData->size(); ++i){
                    std::cout << (*stepData)[i];
                    if (i + 1 < stepData->size()){
                        std::cout << ", ";
                    }
                }
                std::cout << "]" << std::endl;
            }
    };
    Command samplerCommand{
            "Sampler", "Samp", "Plays a sampler voice",
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd), 
              Parameter("Vel", "V", 0, 127, 4, 64, Step::velInd), 
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                sendSequenceNote(static_cast<CommandType>(static_cast<std::size_t>(sequenceContext->machineType)), stepData, sequenceContext);
            }
    };
    Command wavetableSynthCommand{
            "WavetableSynth", "Wave", "Plays the internal wavetable synth",
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd),
              Parameter("Vel", "V", 0, 127, 4, 64, Step::velInd),
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                sendSequenceNote(CommandType::WavetableSynth, stepData, sequenceContext);
            }
    };
    Command drumSynthCommand{
            "DrumSynth", "Drum", "Plays the internal six-part drum synth",
            { Parameter("Note", "N", 0, 127, 1, 36, Step::noteInd),
              Parameter("Vel", "V", 0, 127, 4, 96, Step::velInd),
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                if ((*stepData)[Step::noteInd] > 0)
                    sendSequenceNote(CommandType::DrumSynth, stepData, sequenceContext);
            }
    };
    Command fmSynthCommand{
            "FmSynth", "FM", "Plays the internal four-operator FM synth",
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd),
              Parameter("Vel", "V", 0, 127, 4, 96, Step::velInd),
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                if ((*stepData)[Step::noteInd] > 0)
                    sendSequenceNote(CommandType::FmSynth, stepData, sequenceContext);
            }
    };
    Command toggleAux1Command{
            "ToggleAux1", "TAUX1", "Toggles the enabled state of the aux [1] send on the sequence's machine stack",
            { Parameter("Aux", "-", 0, 0, 1, 0, Step::noteInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::velInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::lengthInd)},
            Step::noteInd,
            Step::noteInd,
            Step::lengthInd,
            [](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                juce::ignoreUnused(stepData);
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                assert(CommandData::machineUtils != nullptr);
                CommandData::machineUtils->toggleAuxSendForStack(
                    static_cast<unsigned short>(sequenceContext->machineId), true);
            }
    };
    Command toggleAux2Command{
            "ToggleAux2", "TAUX2", "Toggles the enabled state of the aux [2] send on the sequence's machine stack",
            { Parameter("Aux", "-", 0, 0, 1, 0, Step::noteInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::velInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::lengthInd)},
            Step::noteInd,
            Step::noteInd,
            Step::lengthInd,
            [](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                juce::ignoreUnused(stepData);
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                assert(CommandData::machineUtils != nullptr);
                CommandData::machineUtils->toggleAuxSendForStack(
                    static_cast<unsigned short>(sequenceContext->machineId), false);
            }
    };
    Command filterCutoffCommand{
            "FilterCutoff", "COFF", "Sets the filter cutoff on the sequence's machine stack",
            { Parameter("Cutoff", "VAL", 20, 20000, 50, 2000, Step::noteInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::velInd),
              Parameter("Off", "-", 0, 0, 1, 0, Step::lengthInd)},
            Step::noteInd,
            Step::noteInd,
            Step::lengthInd,
            [](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                assert(CommandData::machineUtils != nullptr);
                const double cutoffHz = (*stepData)[Step::noteInd];
                if (cutoffHz > 0.0)
                    CommandData::machineUtils->setFilterCutoffHzForStack(
                        static_cast<unsigned short>(sequenceContext->machineId), cutoffHz);
            }
    };

    Command mykLangCommand{
            "MykLang", "Lang", "Sends a note to the live coding language machine",
            { Parameter("Note", "N", 0, 127, 1, 32, Step::noteInd),
              Parameter("Vel", "V", 0, 127, 4, 64, Step::velInd),
              Parameter("Dur", "D", 0, 16, 1, 1, Step::lengthInd)},
            Step::noteInd,
            Step::velInd,
            Step::lengthInd,
            [sendSequenceNote](std::vector<double>* stepData, const SequenceReadOnly* sequenceContext) {
                assert(stepData->size() == Step::maxInd + 1);
                assert(sequenceContext != nullptr);
                sendSequenceNote(CommandType::MykLang, stepData, sequenceContext);
            }
    };

    CommandData::commands[midiNote.shortName] = midiNote;
    CommandData::commands[logCommand.shortName] = logCommand;
    CommandData::commands[samplerCommand.shortName] = samplerCommand;
    CommandData::commands[wavetableSynthCommand.shortName] = wavetableSynthCommand;
    CommandData::commands[drumSynthCommand.shortName] = drumSynthCommand;
    CommandData::commands[fmSynthCommand.shortName] = fmSynthCommand;
    CommandData::commands[toggleAux1Command.shortName] = toggleAux1Command;
    CommandData::commands[toggleAux2Command.shortName] = toggleAux2Command;
    CommandData::commands[filterCutoffCommand.shortName] = filterCutoffCommand;
    CommandData::commands[mykLangCommand.shortName] = mykLangCommand;

    CommandData::commandsDouble[static_cast<double>(CommandType::MidiNote)] = midiNote;
    CommandData::commandsDouble[static_cast<double>(CommandType::Log)] = logCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::Sampler)] = samplerCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::WavetableSynth)] = wavetableSynthCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::DrumSynth)] = drumSynthCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::FmSynth)] = fmSynthCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::ToggleAux1)] = toggleAux1Command;
    CommandData::commandsDouble[static_cast<double>(CommandType::ToggleAux2)] = toggleAux2Command;
    CommandData::commandsDouble[static_cast<double>(CommandType::FilterCutoff)] = filterCutoffCommand;
    CommandData::commandsDouble[static_cast<double>(CommandType::MykLang)] = mykLangCommand;
    // CommandData::commands[sample.shortName] = sample;
    // CommandData::commandsDouble[2] = sample;
}


Command& CommandProcessor::getCommand(double commandInd) {
    if (CommandData::commands.size() == 0){
        CommandProcessor::initialiseCommands();
    }
    assert(CommandData::commandsDouble.find(commandInd) != CommandData::commandsDouble.end());
    
    auto it = CommandData::commandsDouble.find(commandInd);
    if (it != CommandData::commandsDouble.end()) {
        return it->second;
    }
    throw std::runtime_error("Command not found: " + std::to_string(commandInd));
}

// // Get a command by name
Command& CommandProcessor::getCommand(const std::string& commandName) {
    if (CommandData::commands.size() == 0){
        CommandProcessor::initialiseCommands();
    }
    auto it = CommandData::commands.find(commandName);
    if (it != CommandData::commands.end()) {
        return it->second;
    }
    throw std::runtime_error("Command not found: " + commandName);
}


void CommandProcessor::executeCommand(double cmdInd, std::vector<double>* params, const SequenceReadOnly* sequenceContext)
{
    if (CommandData::commands.size() == 0){
        CommandProcessor::initialiseCommands();
    }
    assert(CommandData::commandsDouble.find(cmdInd) != CommandData::commandsDouble.end());
    CommandData::commandsDouble[cmdInd].execute(params, sequenceContext);// later: add in other stuff commands need
}


int CommandProcessor::countCommands()
{
    if (CommandData::commands.size() == 0){
        CommandProcessor::initialiseCommands();
    }
    return static_cast<int>(CommandData::commands.size());
}

void CommandProcessor::assignMachineUtils(MachineUtilsAbs* _machineUtils)
{
    CommandData::machineUtils = _machineUtils; 
}

void CommandProcessor::sendAllNotesOff()
{
    CommandData::machineUtils->allNotesOff();
}
void CommandProcessor::sendQueuedMIDI(long tick)
{
    CommandData::machineUtils->sendQueuedMessages(tick);
}
void CommandProcessor::beginHeldNote(CommandType machineType, unsigned short machineId,
                                     unsigned short note, unsigned short velocity)
{
    if (CommandData::machineUtils != nullptr)
        CommandData::machineUtils->beginHeldNote(machineType, machineId, note, velocity);
}
void CommandProcessor::endHeldNote(CommandType machineType, unsigned short machineId,
                                   unsigned short note)
{
    if (CommandData::machineUtils != nullptr)
        CommandData::machineUtils->endHeldNote(machineType, machineId, note);
}
