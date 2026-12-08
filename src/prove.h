#ifndef PROVE_H_INCLUDED
#define PROVE_H_INCLUDED

#include <cstdint>

#include "misc.h"
#include "types.h"

namespace Stockfish {

class Position;

/// The "prove" command builds the proof tree of a win of the side to move (the attacker)
/// and prints it: every attacker move of the tree, down to game ends and tablebase
/// positions. The search results (the TT) are used only as hints: every node is proven by
/// expanding all defender moves, so a wrong mate score (e.g. a TT key collision) can only
/// make the proof fail. The proof runs in its own thread: "stop" and "quit" end it,
/// "isready" is answered at once, and all other commands wait for it to finish.
///
/// The root move (given or the TT move) is proven against each defender reply separately,
/// the easiest replies first, each with an equal share of the node budget (the nodes of the
/// searches and the positions the prover visits). Then the replies whose share ran out get
/// the rest of the budget. A reply that isn't proven stays open.
///
/// prove mate <moves> | plies <plies> [nodes <n>] [searchnodes <n>] [move <move>]
///
/// searchnodes: the node limit of each search of the proof (at most what is left of the share
/// of the reply), default 1500000. An attacker node whose search finds no mate in its budget
/// fails ("open fail"), so a mate the searches miss makes the proof fail too: a retry with a
/// larger limit (and budget) tells such a mate from one that doesn't exist.
///
/// Output:
/// proof <fen> <move> <plies>   an attacker move, plies to the end of the game (at most); the
///                              proof lines of the proven replies start at the position after
///                              them, the root line is printed if all replies are proven
/// proofroot <move>             the root move
/// proofreply <move> ok plies <plies> positions <n> nodes <n>
/// proofreply <move> open <budget|fail|stopped> nodes <n>
///                              a defender reply to the root move
/// proofend <ok|partial|fail|stopped> plies <plies> open <n> positions <n> searches <n>
///          nodes <n> time <ms>
///                              plies: of the proof (ok) or the budget (otherwise);
///                              partial: some replies are proven

namespace Prove {

struct Params {
  int plies = 0;              // the proof is at most that long
  int64_t nodes = 0;          // the node budget, shared by the defender replies (0: no limit)
  int64_t searchNodes = 1500000; // the node limit of each search of the proof (searchnodes)
  Move move = MOVE_NONE;      // the root move (MOVE_NONE: the TT move)
};

void start(Position& pos, const Params& params);
void stop();
void wait();

} // namespace Prove

} // namespace Stockfish

#endif // #ifndef PROVE_H_INCLUDED
