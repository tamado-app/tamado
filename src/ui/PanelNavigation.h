#pragma once

#include <string>

namespace tamado {

enum class PanelSection { Summary, Audio, Media, Devices, AiQuotas, System, Focus, KeepAwake };

// Stable content identity shared by capsule hit areas and popup navigation.
struct PanelTarget {
    PanelSection section = PanelSection::Summary;
    std::wstring id;
    bool operator==(const PanelTarget&) const = default;
};

} // namespace tamado
