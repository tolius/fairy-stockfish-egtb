# Fairy-Stockfish + Antichess / Atomic DTW EGTB

This version is a [clone](https://github.com/fairy-stockfish/Fairy-Stockfish/tree/9f778da667f6e07dae1e85d3e2ea204fc6dee94d) of the original program with added ability to work with antichess and atomic endgame tablebases with DTW (Depth To Win) metric.
The program is intended to be used as an engine for [Solver](https://github.com/tolius/solver).

The variant of the tablebases is chosen at compile time with the CMake option `EGTB_VARIANT`: `ANTI` (antichess, `.an2` files, 2-4 pieces) or `ATOMIC` (atomic, `.at2` files, 3-5 pieces; the engine name contains "atomic"). The tables are read from the `SyzygyPath` folder and probed up to `SyzygyProbeLimit` pieces.
In clearly winning positions (a root score of at least +15 pawns), the atomic build searches for mates: moves that threaten to blast the enemy king are extended and not reduced, like checks, and a leaf whose king can be blasted is searched one ply deeper. With more than one thread, all threads except the main thread then search only for mates (without futility pruning, ProbCut and null move pruning), while the main thread keeps reporting normal scores.
In antichess the winning move is often one the evaluation dislikes (e.g. a piece sacrifice), so it is searched late and with reductions, and the engine misses the mate behind it. With at least 5 threads, from depth 7 on the last half of the helper threads split the root moves among themselves: each searches only its share of them (about 6 moves with 12 threads), the other threads search normally. A mate found by a helper thread is only a hint: the main thread searches its move first in its next iteration and reports the mate only if it confirms it (a helper's mate can be wrong), and after a stop a helper's mate better than the main thread's result is not used.
The command `prove mate <moves> [nodes <n>] [searchnodes <n>] [move <move>]` (or `plies <plies>` instead of `mate`) builds the proof tree of a win of the side to move in the current position, normally right after a search that found the mate. The root move (`move`, by default the TT move) is proven against each defender reply separately, the easiest replies first, each with an equal share of the budget of n nodes (the nodes of the searches of the proof and the positions it visits; without `nodes` there is no limit), then the replies whose share ran out again with the rest of the budget. Where the TT gives no usable hint, the proof searches for the winning move, each search with at most `searchnodes` nodes (by default 1500000, and at most what is left of the share of the reply); a mate these searches miss also makes the proof fail, so a retry with larger limits tells it from a mate that doesn't exist. It prints a line `proof <fen> <move> <plies>` for every winning-side move of the proofs of the proven replies (down to game ends and tablebase positions; the root line if all are proven), then `proofroot <move>`, a line `proofreply <move> ok plies <plies> positions <n> nodes <n>` or `proofreply <move> open <budget|fail|stopped> nodes <n>` per reply, and `proofend <ok|partial|fail|stopped> plies <plies> open <n> positions <n> searches <n> nodes <n> time <ms>`. The TT is used only for hints: every defender move is expanded, so a wrong mate score (e.g. a hash collision) can only make the proof fail. The proof runs in its own thread: `stop` ends it, `isready` is answered at once, and other commands wait for it.
Original code and other information is available [here](https://github.com/fairy-stockfish/Fairy-Stockfish).

## Overview

Fairy-Stockfish is a chess variant engine derived from [Stockfish](https://github.com/official-stockfish/Stockfish/) designed for the support of fairy chess variants and easy extensibility with more games. It can play various regional, historical, and modern chess variants as well as [games with user-defined rules](https://github.com/ianfab/Fairy-Stockfish/wiki/Variant-configuration). For [compatibility with graphical user interfaces](https://github.com/ianfab/Fairy-Stockfish/wiki/Graphical-user-interfaces) it supports the UCI, UCCI, USI, UCI-cyclone, and CECP/XBoard protocols.

## Terms of use

Fairy-Stockfish is free, and distributed under the **GNU General Public License version 3**
(GPL v3). Essentially, this means you are free to do almost exactly
what you want with the program, including distributing it among your
friends, making it available for download from your website, selling
it (either by itself or as part of some bigger software package), or
using it as the starting point for a software project of your own.

The only real limitation is that whenever you distribute Fairy-Stockfish in
some way, you MUST always include the full source code, or a pointer
to where the source code can be found, to generate the exact binary
you are distributing. If you make any changes to the source code,
these changes must also be made available under the GPL.

For full details, read the copy of the GPL v3 found in the file named
[*Copying.txt*](https://github.com/fairy-stockfish/Fairy-Stockfish/blob/master/Copying.txt).
