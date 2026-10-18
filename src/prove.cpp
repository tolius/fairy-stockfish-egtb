#include <algorithm>
#include <atomic>
#include <climits>
#include <memory>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "movegen.h"
#include "position.h"
#include "prove.h"
#include "search.h"
#include "thread.h"
#include "tt.h"
#include "uci.h"
#include "syzygy/tbprobe.h"

namespace Stockfish {

namespace TB = Tablebases;

namespace {

  // Plies of a node that isn't proven (a result of the functions below)
  constexpr int NOT_PROVEN = -1;

  // How often the progress is printed
  constexpr TimePoint InfoInterval = 10000;

  // The searches at attacker nodes without a usable hint: nodes per search (at most the rest
  // of the budget of the reply) and searches per node (the moves that failed are excluded)
  constexpr int64_t SearchNodes = 1500000;
  constexpr int Tries = 2;

  bool contains(const std::vector<Move>& moves, Move m) {
    return std::find(moves.begin(), moves.end(), m) != moves.end();
  }

  /// Prover builds the proof by a depth-first search with a budget of plies: an attacker
  /// node needs one move whose defender node is proven with one ply less, a defender node
  /// needs all moves. Proven and failed nodes are kept in a table with the full keys (not in
  /// the TT), so the proof is a DAG. Plies strictly decrease along its moves, so it has no
  /// cycles.

  class Prover {

  public:
    Prover(Position& rootPos, const Prove::Params& p);
    void run();

    std::atomic_bool stopRequested{false};

  private:
    struct Entry {
      int plies = NOT_PROVEN;  // proven: plies to the end of the game (the attacker's move below)
      int failed = NOT_PROVEN; // the largest budget that failed
      Move move = MOVE_NONE;
    };

    // A defender reply to the root move
    struct Reply {
      Move move;
      int plies = NOT_PROVEN;   // proven: plies to the end of the game after the reply
      const char* why = "";     // not proven: "budget" (its nodes ran out), "fail", "stopped"
      uint64_t nodes = 0;
      uint64_t positions = 0;   // printed for this reply
    };

    int partial();
    void print_partial(bool isProven);
    int attacker(int budget, int ply);
    int defender(int budget, int ply);
    bool leaf(bool isAttacker, int ply, const std::vector<Move>& moves, int& plies);
    int tt_plies(Move m, bool isAttacker);
    Move search(int budget, const std::vector<Move>& moves, const std::vector<Move>& excluded, Value& score);
    void print(bool isAttacker);
    void progress();
    bool aborted();
    std::vector<Move> legal_moves() const;
    // The key of the position for the table of the proof: Position::key() changes with the
    // rule50 count (for the TT), so the same position would be proven and printed again
    Key key() const { return pos.state()->key; }
    void do_move(Move m);
    void undo_move(Move m);

    Position pos;
    StateListPtr states;      // the root state and the current line
    StateListPtr setupStates; // of the last "go" (the GUI's position may point there)
    Prove::Params params;
    std::unordered_map<Key, Entry> table;
    std::unordered_set<Key> printed;
    uint64_t positions = 0, searches = 0, calls = 0;
    uint64_t nodes = 0;        // the nodes of the searches and the positions the prover visited
    uint64_t replyEnd = 0;     // the node budget of the current reply ends here (0: no budget)
    TimePoint startTime, lastInfo;
    bool replyOut = false;     // the node budget of the current reply ran out
    Move rootMove = MOVE_NONE;
    std::vector<Reply> replies;
  };

  std::unique_ptr<Prover> prover;
  std::thread proverThread;


  /// The root position with its game history (for repetitions), set up like the root
  /// positions of the search threads in ThreadPool::start_thinking(). The searches of the
  /// proof replace Threads.setupStates, which is restored at the end.

  Prover::Prover(Position& rootPos, const Prove::Params& p) : params(p) {

    states = StateListPtr(new std::deque<StateInfo>(1));
    pos.set(rootPos.variant(), rootPos.fen(), rootPos.is_chess960(), &states->back(), Threads.main());
    states->back() = *rootPos.state();
    setupStates = std::move(Threads.setupStates);

    // Set the tablebase limits as for a search
    Search::RootMoves rootMoves;
    TB::rank_root_moves(pos, rootMoves);
  }

  void Prover::run() {

    startTime = lastInfo = now();
    int plies = partial();
    uint64_t proofNodes = nodes; // printing makes moves too

    Threads.setupStates = std::move(setupStates);

    print_partial(plies != NOT_PROVEN);

    size_t open = std::count_if(replies.begin(), replies.end(),
                                [](const Reply& r) { return r.plies == NOT_PROVEN; });
    sync_cout << "proofend " << (  plies != NOT_PROVEN   ? "ok"
                               : stopRequested         ? "stopped"
                               : open < replies.size() ? "partial" : "fail")
              << " plies "     << (plies != NOT_PROVEN ? plies : params.plies)
              << " open "      << open
              << " positions " << positions
              << " searches "  << searches
              << " nodes "     << proofNodes
              << " time "      << now() - startTime << sync_endl;
  }


  /// Prover::partial() proves the root move against each defender reply separately, the
  /// easiest replies (the shortest TT mates) first, each with an equal share of the node
  /// budget, then the replies whose share ran out again with the rest of the budget. A reply
  /// that isn't proven stays open, and the next one is tried. Returns the plies of the root
  /// if all replies are proven.

  int Prover::partial() {

    std::vector<Move> moves = legal_moves();
    int plies;
    if (leaf(true, 0, moves, plies))
        return plies != NOT_PROVEN && plies <= params.plies ? plies : NOT_PROVEN;

    // The root move: given (the solver's move), the TT move, or the best move of a search
    rootMove = params.move;
    if (!rootMove)
    {
        bool ttHit;
        TTEntry* tte = TT.probe(pos.key(), ttHit);
        if (ttHit && contains(moves, tte->move()))
            rootMove = tte->move();
        else
        {
            Value score;
            rootMove = search(params.plies, moves, {}, score);
        }
    }
    if (!contains(moves, rootMove))
        return NOT_PROVEN;

    Key rootKey = key();
    do_move(rootMove);

    std::vector<Move> defMoves = legal_moves();
    if (leaf(false, 1, defMoves, plies))
    {
        undo_move(rootMove);
        if (plies == NOT_PROVEN || plies + 1 > params.plies)
            return NOT_PROVEN;
        table[rootKey] = Entry{plies + 1, NOT_PROVEN, rootMove};
        return plies + 1;
    }

    std::vector<std::pair<int, Move>> order;
    for (Move m : defMoves)
    {
        int p = tt_plies(m, false);
        order.emplace_back(p == NOT_PROVEN ? INT_MAX : p, m);
    }
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });

    for (const auto& [hint, m] : order)
        replies.push_back(Reply{m});

    // Tries to prove the reply with a budget of n nodes (0: no budget)
    auto prove_reply = [&](Reply& r, uint64_t n) {
        uint64_t start = nodes;
        replyEnd = n ? start + n : 0;
        replyOut = false;
        if (!aborted())
        {
            do_move(r.move);
            r.plies = attacker(params.plies - 2, 2);
            undo_move(r.move);
        }
        if (r.plies == NOT_PROVEN)
            r.why = stopRequested ? "stopped" : replyOut ? "budget" : "fail";
        r.nodes += nodes - start;
    };

    // Pass 1: each reply gets an equal share of the budget. Pass 2: what is left is shared by
    // the replies whose share ran out (each gets what is left divided by the number of the
    // remaining ones); the TT and the table of the proof keep what pass 1 found.
    uint64_t total = uint64_t(params.nodes), start = nodes;
    uint64_t share = total ? std::max(total / replies.size(), uint64_t(1)) : 0;
    for (Reply& r : replies)
        prove_reply(r, share);

    std::vector<Reply*> again;
    for (Reply& r : replies)
        if (r.plies == NOT_PROVEN && std::string(r.why) == "budget")
            again.push_back(&r);
    for (size_t i = 0; i < again.size() && !stopRequested; ++i)
    {
        uint64_t left = start + total > nodes ? start + total - nodes : 0;
        uint64_t n = left / (again.size() - i);
        if (n <= share / 10) // not worth it
            break;
        prove_reply(*again[i], n);
    }
    replyEnd = 0;
    replyOut = false;

    int worst = 0;
    for (const Reply& r : replies)
        if (r.plies != NOT_PROVEN)
            worst = std::max(worst, r.plies + 1);
    bool all = std::all_of(replies.begin(), replies.end(),
                           [](const Reply& r) { return r.plies != NOT_PROVEN; });
    if (all)
        table[key()].plies = worst;
    undo_move(rootMove);

    if (!all)
        return NOT_PROVEN;
    table[rootKey] = Entry{worst + 1, NOT_PROVEN, rootMove};
    return worst + 1;
  }


  /// Prover::print_partial() prints the proofs of the proven replies (each from the position
  /// after the reply), then the root line if all are proven, then a line per reply.

  void Prover::print_partial(bool isProven) {

    if (rootMove)
    {
        do_move(rootMove);
        for (Reply& r : replies)
            if (r.plies != NOT_PROVEN)
            {
                uint64_t before = positions;
                do_move(r.move);
                print(true);
                undo_move(r.move);
                r.positions = positions - before;
            }
        undo_move(rootMove);
    }
    if (isProven)
        print(true); // the root line; the replies are printed already

    if (rootMove)
        sync_cout << "proofroot " << UCI::move(pos, rootMove) << sync_endl;
    if (rootMove)
        for (const Reply& r : replies)
        {
            do_move(rootMove);
            std::string move = UCI::move(pos, r.move);
            undo_move(rootMove);
            if (r.plies != NOT_PROVEN)
                sync_cout << "proofreply " << move << " ok plies " << r.plies
                          << " positions " << r.positions << " nodes " << r.nodes << sync_endl;
            else
                sync_cout << "proofreply " << move << " open " << r.why
                          << " nodes " << r.nodes << sync_endl;
        }
  }


  /// Prover::attacker() proves a win of the side to move in at most `budget` plies. Moves
  /// are tried in this order: the move of the TT entry, the moves whose TT entries promise
  /// a win in the budget (the shortest first), the best moves of searches. The TT move goes
  /// first even if a hint promises a shorter mate: its line was searched, so its subtree is
  /// mostly in the TT (preferring the shortest hints made proofs much slower).

  int Prover::attacker(int budget, int ply) {

    if (aborted())
        return NOT_PROVEN;

    std::vector<Move> moves = legal_moves();
    int plies;
    if (leaf(true, ply, moves, plies))
        return plies != NOT_PROVEN && plies <= budget ? plies : NOT_PROVEN;

    if (budget < 1)
        return NOT_PROVEN;

    // References to the elements of an unordered_map stay valid when it grows
    Entry& e = table[key()];
    if (e.plies != NOT_PROVEN && e.plies <= budget)
        return e.plies;
    if (e.failed >= budget)
        return NOT_PROVEN;

    progress();

    std::vector<Move> tried;
    auto attempt = [&](Move m) {
        if (contains(tried, m))
            return false;
        tried.push_back(m);
        do_move(m);
        int p = defender(budget - 1, ply + 1);
        undo_move(m);
        if (p == NOT_PROVEN)
            return false;
        if (e.plies == NOT_PROVEN || p + 1 < e.plies)
            e.plies = p + 1, e.move = m;
        return true;
    };

    bool ttHit;
    TTEntry* tte = TT.probe(pos.key(), ttHit);
    if (ttHit && contains(moves, tte->move()) && attempt(tte->move()))
        return e.plies;

    std::vector<std::pair<int, Move>> hints;
    for (Move m : moves)
        if (!contains(tried, m))
        {
            int p = tt_plies(m, true);
            if (p != NOT_PROVEN && p <= budget)
                hints.emplace_back(p, m);
        }
    std::stable_sort(hints.begin(), hints.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [p, m] : hints)
        if (attempt(m))
            return e.plies;

    for (int i = 0; i < Tries && tried.size() < moves.size() && !aborted(); ++i)
    {
        Value score;
        Move m = search(budget, moves, tried, score);
        if (score < VALUE_MATE_IN_MAX_PLY || VALUE_MATE - score > budget)
            break;
        if (attempt(m))
            return e.plies;
    }

    if (!aborted())
        e.failed = std::max(e.failed, budget);
    return NOT_PROVEN;
  }


  /// Prover::defender() proves that the side to move loses in at most `budget` plies. The
  /// moves that are most likely to refute the proof go first: those without a TT mate, then
  /// the longest mates.

  int Prover::defender(int budget, int ply) {

    if (aborted())
        return NOT_PROVEN;

    std::vector<Move> moves = legal_moves();
    int plies;
    if (leaf(false, ply, moves, plies))
        return plies != NOT_PROVEN && plies <= budget ? plies : NOT_PROVEN;

    if (budget < 1)
        return NOT_PROVEN;

    Entry& e = table[key()];
    if (e.plies != NOT_PROVEN && e.plies <= budget)
        return e.plies;
    if (e.failed >= budget)
        return NOT_PROVEN;

    std::vector<std::pair<int, Move>> order;
    for (Move m : moves)
    {
        int p = tt_plies(m, false);
        order.emplace_back(p == NOT_PROVEN ? INT_MAX : p, m);
    }
    std::stable_sort(order.begin(), order.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });

    int worst = 0;
    for (const auto& [hint, m] : order)
    {
        do_move(m);
        int p = attacker(budget - 1, ply + 1);
        undo_move(m);
        if (p == NOT_PROVEN)
        {
            if (!aborted())
                e.failed = std::max(e.failed, budget);
            return NOT_PROVEN;
        }
        worst = std::max(worst, p + 1);
    }

    if (e.plies == NOT_PROVEN || worst < e.plies)
        e.plies = worst;
    return e.plies;
  }


  /// Prover::leaf() checks for a game end (also a draw by repetition or the n-move rule on
  /// the current line) and a tablebase position. If it is one, sets `plies` to the plies to
  /// the attacker's win, NOT_PROVEN if the attacker doesn't win, and returns true.

  bool Prover::leaf(bool isAttacker, int ply, const std::vector<Move>& moves, int& plies) {

    Value result;
    bool gameEnd = pos.is_game_end(result, ply);
    if (!gameEnd && moves.empty())
    {
        gameEnd = true;
        result = pos.checkers() ? pos.checkmate_value(ply) : pos.stalemate_value(ply);
    }
    if (gameEnd)
    {
        bool attackerWins = isAttacker ? result >= VALUE_MATE_IN_MAX_PLY : result <= VALUE_MATED_IN_MAX_PLY;
        plies = attackerWins ? 0 : NOT_PROVEN;
        return true;
    }

    Value v = TB::probe_dtw(pos, 0);
    if (v == VALUE_NONE)
        return false;
    plies =  isAttacker && v >= VALUE_MATE_IN_MAX_PLY  ? VALUE_MATE - v
           : !isAttacker && v <= VALUE_MATED_IN_MAX_PLY ? VALUE_MATE + v
                                                        : NOT_PROVEN;
    return true;
  }


  /// Prover::tt_plies() returns the plies to the attacker's win after the move by the TT
  /// entry of the next position (a hint), NOT_PROVEN if it has none. TT mate values are
  /// stored relative to their positions. Only a bound that promises the mate counts: the
  /// search stores e.g. "the defender is mated in k plies or later" (a lower bound for the
  /// defender) when it refutes an attacker move that doesn't mate faster than the best one.

  int Prover::tt_plies(Move m, bool isAttacker) {

    do_move(m);
    bool ttHit;
    TTEntry* tte = TT.probe(pos.key(), ttHit);
    Value v = ttHit ? tte->value() : VALUE_NONE;
    Bound b = ttHit ? tte->bound() : BOUND_NONE;
    undo_move(m);

    if (v == VALUE_NONE)
        return NOT_PROVEN;
    // After the attacker's move, the defender is to move: its value is at most v (upper
    // bound); after the defender's move, the attacker's value is at least v (lower bound)
    if (isAttacker)
        return v <= VALUE_MATED_IN_MAX_PLY && (b & BOUND_UPPER) ? VALUE_MATE + v + 1 : NOT_PROVEN;
    return v >= VALUE_MATE_IN_MAX_PLY && (b & BOUND_LOWER) ? VALUE_MATE - v + 1 : NOT_PROVEN;
  }


  /// Prover::search() searches the current position (with all threads) for a mate in the
  /// budget. The excluded moves (those that failed) are not searched.

  Move Prover::search(int budget, const std::vector<Move>& moves, const std::vector<Move>& excluded, Value& score) {

    Search::LimitsType limits;
    limits.startTime = now();
    limits.silent = true;
    limits.mateStop = budget;
    // Not beyond the node budget of the reply
    limits.nodes = SearchNodes;
    if (replyEnd)
        limits.nodes = std::min(limits.nodes, std::max(int64_t(1), int64_t(replyEnd) - int64_t(nodes)));
    for (Move m : moves)
        if (!contains(excluded, m))
            limits.searchmoves.push_back(m);

    // The current state with its line (for repetitions); start_thinking() takes it over
    StateListPtr searchStates(new std::deque<StateInfo>(1));
    searchStates->back() = *pos.state();

    Threads.start_thinking(pos, searchStates, limits);
    if (stopRequested) // "stop" may have come before start_thinking() reset Threads.stop
        Threads.stop = true;
    Threads.main()->wait_for_search_finished();
    ++searches;
    nodes += Threads.nodes_searched();

    const Search::RootMove& rm = Threads.main()->bestThread->rootMoves[0];
    score = rm.score;
    return rm.pv[0];
  }


  /// Prover::print() prints the attacker moves of the proof, each position once

  void Prover::print(bool isAttacker) {

    if (!printed.insert(key()).second)
        return;

    auto it = table.find(key());
    if (it == table.end() || it->second.plies == NOT_PROVEN) // a game end or a tablebase position
        return;

    if (isAttacker)
    {
        Move m = it->second.move;
        sync_cout << "proof " << pos.fen() << ' ' << UCI::move(pos, m) << ' ' << it->second.plies << sync_endl;
        ++positions;
        do_move(m);
        print(false);
        undo_move(m);
    }
    else
        for (Move m : legal_moves())
        {
            do_move(m);
            print(true);
            undo_move(m);
        }
  }

  void Prover::progress() {

    if (++calls % 1024)
        return;

    TimePoint t = now();
    if (t - lastInfo < InfoInterval)
        return;

    lastInfo = t;
    sync_cout << "info string prove positions " << table.size()
              << " searches " << searches
              << " nodes " << nodes
              << " time " << t - startTime << sync_endl;
  }

  /// Prover::aborted() checks whether the proof is stopped or the node budget of the current
  /// reply ran out. Then nodes that aren't proven are not stored as failed.

  bool Prover::aborted() {

    if (replyEnd && nodes >= replyEnd)
        replyOut = true;
    return stopRequested || replyOut;
  }

  // The legal moves are kept on the heap: a MoveList is large and the proof is deep
  std::vector<Move> Prover::legal_moves() const {

    std::vector<Move> moves;
    for (const auto& m : MoveList<LEGAL>(pos))
        moves.push_back(m);
    return moves;
  }

  void Prover::do_move(Move m) {

    ++nodes;
    states->emplace_back();
    pos.do_move(m, states->back());
  }

  void Prover::undo_move(Move m) {

    pos.undo_move(m);
    states->pop_back();
  }

} // namespace


/// Prove::start() starts a proof of the given position in its own thread

void Prove::start(Position& pos, const Params& params) {

  wait();
  Threads.main()->wait_for_search_finished();

  prover = std::make_unique<Prover>(pos, params);
  proverThread = std::thread([] { prover->run(); });
}


/// Prove::stop() asks a running proof to stop (it prints "proofend stopped")

void Prove::stop() {

  if (prover)
  {
      prover->stopRequested = true;
      Threads.stop = true;
  }
}


/// Prove::wait() waits for the proof to finish

void Prove::wait() {

  if (proverThread.joinable())
      proverThread.join();
  prover.reset();
}

} // namespace Stockfish
