#include "FactoryPresets.h"
#include "Params.h"

namespace stdn
{

void registerFactoryPresets (st::PresetManager& pm)
{
    using namespace ids;
    using Values = std::vector<std::pair<juce::String, float>>;
    auto add = [&pm] (const char* name, const char* category, const Values& v) { pm.addFactoryPreset (name, category, v); };

    // The threshold is only a starting point: it depends on the guitar, the room and the interface gain.
    add ("Init", "Basics", {});
    add ("Gentle", "Basics", { { threshold, -56.0f }, { strength, 45.0f }, { release, 60.0f } });
    add ("Extreme Noise", "Basics", { { threshold, -38.0f }, { strength, 100.0f }, { release, 10.0f } });

    add ("Humbucker Rhythm", "Guitar", { { threshold, -52.0f }, { strength, 85.0f }, { release, 10.0f } });
    add ("Single Coils", "Guitar", { { threshold, -44.0f }, { strength, 90.0f }, { release, 20.0f } });
    add ("Tight Chugs", "Guitar", { { threshold, -44.0f }, { strength, 100.0f }, { release, 4.0f } });
    add ("Sustained Lead", "Guitar", { { threshold, -58.0f }, { strength, 75.0f }, { release, 90.0f } });
    add ("Ring Out", "Guitar", { { threshold, -60.0f }, { strength, 70.0f }, { release, 200.0f } });
    add ("Clean & Edge", "Guitar", { { threshold, -60.0f }, { strength, 55.0f }, { release, 80.0f } });
    add ("Bass DI", "Bass", { { threshold, -54.0f }, { strength, 75.0f }, { release, 45.0f } });
}

} // namespace stdn
