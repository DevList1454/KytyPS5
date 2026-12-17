// SPDX-License-Identifier: GPL-2.0-or-later
using System;

namespace KytyLauncher {

// The Game page's start-up skip: off by default. On, Play sends KYTY_SKIP_INTRO=2: Demon's Souls starts at its title
// screen without the splash screens or the opening cinematic, the title's emblem and its sound kept
// (src/loader/startupMovies.h). Off, nothing: the start-up as it is. A KYTY_SKIP_INTRO the game would get anyway (the
// Command-line options' -Set pair, else the launcher's own environment, which the game inherits) wins: the switch is
// not offered then, and Play sends nothing of it.
static class SkipIntro {
	public const string Variable = "KYTY_SKIP_INTRO";
	// The value the switch sets: the splash screens and the opening cinematic (1 would be the splash screens only).
	public const string Value = "2";

	// The value already set for the game, or null: the switch is offered.
	public static string SetElsewhere(Func<string, string> variable) {
		var text = variable(Variable);
		return string.IsNullOrEmpty(text) ? null : text;
	}

	// The text under the switch: what it does, or the value that wins.
	public static string Description(string setElsewhere) {
		return setElsewhere == null ? Strings.T("skipintro.desc") : Strings.F("skipintro.set", Variable, setElsewhere);
	}

	// Play's -Set pair for it, or null: only when on and not set elsewhere.
	public static string Set(bool on, string setElsewhere) {
		return on && setElsewhere == null ? Variable + "=" + Value : null;
	}
}

}
