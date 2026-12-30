#pragma once

namespace water_monitor {

// Local pressure evidence available at the time of a tank observation.
// Running confirms the interval begun at Engaged. Shutdown includes both
// the pause and any subsequent repressurization.
enum class RatePhase { Unknown, Off, Starting, Engaged, Running, Failed, Shutdown };

}  // namespace water_monitor
