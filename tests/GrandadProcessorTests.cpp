#include <JuceHeader.h>

#include <cstdlib>
#include <iostream>

#include "TrackerMainProcessor.h"

namespace
{
void require(bool condition, const char* message)
{
    if (!condition) { std::cerr << "FAILED: " << message << '\n'; std::exit(1); }
}
}

int main()
{
    TrackerMainProcessor processor;
    processor.prepareToPlay(48000.0, 128);
    require(processor.getMachineCount(CommandType::GrandadFx) == processor.getMachineStackCount(),
            "each stack owns one persistent GRANDAD instance");
    auto* grandad = dynamic_cast<GrandadFxMachine*>(processor.getMachine(CommandType::GrandadFx, 0));
    require(grandad != nullptr, "GRANDAD is available through generic machine lookup");
    const auto controls = grandad->getControlBoxes({});
    require(controls.size() == 4 && controls[0].size() == 8 && controls[1][0].onInsert && controls[1][4].onInsert,
            "GRANDAD exposes stable generic REC and PLAY controls for MCP");
    require(grandad->supportsFocusedModulation("grid-3-2") && grandad->supportsFocusedModulation("grid-3-5")
                && !grandad->supportsFocusedModulation("grid-1-0"),
            "only continuous GRANDAD grain controls are Focus-modulatable");
    return 0;
}
