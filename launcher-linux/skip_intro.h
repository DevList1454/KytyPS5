#ifndef KYTY_LAUNCHER_LINUX_SKIP_INTRO_H
#define KYTY_LAUNCHER_LINUX_SKIP_INTRO_H

#include <optional>
#include <string>

// The Game page's start-up skip, launcher-windows' SkipIntro.cs: off by default. On, Play sets KYTY_SKIP_INTRO=2:
// Demon's Souls starts at its title screen without the splash screens or the opening cinematic, the title's emblem and
// its sound kept (src/loader/startupMovies.h). Off, nothing: the start-up as it is. A KYTY_SKIP_INTRO the game would
// get anyway (an extra option's pair, else the launcher's own environment, which the game inherits: the variable is not
// one Play clears) wins: the switch is not offered then, and Play sets nothing of it.
namespace SkipIntro {

inline constexpr const char* Variable = "KYTY_SKIP_INTRO";
// The value the switch sets: the splash screens and the opening cinematic (1 would be the splash screens only).
inline constexpr const char* Value = "2";

// The value already set for the game (`variable`: each variable's value as the game will see it, empty when not set),
// or nothing: the switch is offered.
template <typename Variable_>
std::optional<std::string> SetElsewhere(const Variable_& variable) {
	auto text = variable(Variable);
	if (text.empty()) return std::nullopt;
	return text;
}

// Whether Play sets KYTY_SKIP_INTRO=2: on, and not set elsewhere.
inline bool On(bool on, const std::optional<std::string>& set_elsewhere) {
	return on && !set_elsewhere;
}

} // namespace SkipIntro

#endif
