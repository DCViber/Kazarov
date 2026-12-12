// The PS Vita entry point and the few calls a game's main makes into Kazarov's Vita platform layer, the way
// switch_main.hpp serves the Switch.
#pragma once

#include "gfx/gfx.hpp"

/** Entry point callback receiving the composed command-line arguments. */
using VitaRunFunction = int (*)(int, const char **);

/**
 * Runs the game inside KZ_VITA_ROOT (ux0:data/<game>): stdout and stderr go to log.txt there, args.txt
 * adds whitespace-separated command-line words ("--env NAME=VALUE" sets a variable), and with
 * KZ_VITA_MEMLOG=1 memory use is written to memlog.txt every two seconds.
 */
int VitaMain(int argc, const char **argv, VitaRunFunction run);

/** The Vita's screen: 960x544. */
void VitaDisplaySize(int &width, int &height);

/** Picks the render scale for the Vita's screen and graphics memory. */
void VitaConfigureRenderer(gfx::RendererConfig &config);

/** Logs where the game data must go, for a start with none. */
void VitaShowMissingData();
