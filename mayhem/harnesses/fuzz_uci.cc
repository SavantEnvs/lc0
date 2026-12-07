// UCI protocol harness: every input line goes through lc0's own UCI parser
// (UciLoop::ProcessLine: command tokenizing, `position fen ... moves ...`, `go ...`,
// `setoption`), and the resulting position is built exactly as Engine::SetPosition does it
// (engine.cc MakeGameState: Position::FromFen, then ParseMove + ApplyMove + Mirror per move).
// Search is not run (it needs threads and a backend); the controller instead generates the
// legal moves of the final position and round-trips it through BoardToFen.
// State: magic bitboards are initialized once (read-only afterwards); everything else is
// created per input.
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

#include "chess/board.h"
#include "chess/position.h"
#include "chess/uciloop.h"
#include "utils/exception.h"
#include "utils/optionsparser.h"

using namespace lczero;

namespace {
class NullResponder : public StringUciResponder {
 public:
  void SendRawResponses(const std::vector<std::string>&) override {}
};

class BoardController : public EngineControllerBase {
 public:
  void EnsureReady() override {}
  void NewGame() override { board_ = ChessBoard(); }
  void SetPosition(const std::string& fen,
                   const std::vector<std::string>& moves) override {
    Position startpos = Position::FromFen(fen);
    ChessBoard cur_board = startpos.GetBoard();
    for (const auto& move : moves) {
      Move m = cur_board.ParseMove(move);
      cur_board.ApplyMove(m);
      cur_board.Mirror();
    }
    board_ = cur_board;
    (void)board_.GenerateLegalMoves();
    (void)BoardToFen(board_);
  }
  void Go(const GoParams& params) override {
    auto legal = board_.GenerateLegalMoves();
    for (const auto& s : params.searchmoves) {
      Move m = board_.ParseMove(s);
      for (const auto& l : legal) (void)(l == m);
    }
  }
  void PonderHit() override {}
  void Wait() override {}
  void Stop() override {}
  void RegisterUciResponder(UciResponder*) override {}
  void UnregisterUciResponder(UciResponder*) override {}

 private:
  ChessBoard board_;
};
}  // namespace

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  InitializeMagicBitboards();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  NullResponder responder;
  OptionsParser options;
  responder.PopulateParams(&options);
  BoardController controller;
  UciLoop loop(&responder, &options, &controller);
  std::istringstream in(std::string(reinterpret_cast<const char*>(data), size));
  std::string line;
  while (std::getline(in, line)) {
    try {
      if (!loop.ProcessLine(line)) break;
    } catch (const Exception&) {
      // lc0's UCI main loop reports lczero::Exception as an "error" line and continues.
    }
  }
  return 0;
}
