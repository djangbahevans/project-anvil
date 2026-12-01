#include "anvil/core/drag_scroll.hpp"

#include <algorithm>

namespace anvil::core {

double drag_scroll_speed(double outside, double shown) {
    if (outside <= 1.5) {
        return std::max(30.0, shown * (1 + outside));
    }
    if (outside <= 3) {
        return std::max(60.0, shown * (2 + outside));
    }
    return std::max(200.0, shown * (7 + outside));
}

} // namespace anvil::core
