#pragma once

namespace anvil::core {

// How fast a selection that is dragged past the edge of an editor scrolls it, as VS Code does:
// rows (or columns) a second, for a pointer `outside` rows past the edge of an editor that shows
// `shown` of them.
double drag_scroll_speed(double outside, double shown);

} // namespace anvil::core
