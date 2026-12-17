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
    require(processor.getMachineCount(CommandType::GranularFx) == processor.getMachineStackCount(),
            "each stack owns one persistent CHOP machine");
    auto* chop = dynamic_cast<GranularFxMachine*>(processor.getMachine(CommandType::GranularFx, 0));
    require(chop != nullptr, "CHOP is available through generic machine lookup");
    auto controls = chop->getControlBoxes({});
    require(controls[1][0].onInsert && controls[1][3].onInsert && controls[1][9].onInsert,
            "REC, PLAY and FRZ expose numeric MCP set contracts");
    require(chop->supportsFocusedModulation("grid-1-7") && !chop->supportsFocusedModulation("grid-1-0")
            && !chop->supportsFocusedModulation("grid-1-10"),
            "continuous CHOP controls are focus-modulatable while REC and THRU remain direct");
    return 0;
}
