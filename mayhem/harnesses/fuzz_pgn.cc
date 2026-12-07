// PGN opening book harness: PgnReader::AddPgnFile (src/chess/pgn.h; tags, FEN tag, SAN move
// parsing, comments/variations), as used by `lc0 selfplay --openings-pgn=FILE`. Input goes to a
// private temp file under $TMPDIR (the reader takes a path and reads via gzopen).
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "chess/board.h"
#include "chess/pgn.h"
#include "utils/exception.h"

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  lczero::InitializeMagicBitboards();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const char* tmp = getenv("TMPDIR");
  std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/lc0_pgn_XXXXXX";
  int fd = mkstemp(path.data());
  if (fd < 0) return 0;
  size_t off = 0;
  while (off < size) {
    ssize_t n = write(fd, data + off, size - off);
    if (n <= 0) break;
    off += n;
  }
  close(fd);
  try {
    lczero::PgnReader reader;
    reader.AddPgnFile(path);
    auto games = reader.ReleaseGames();
    for (const auto& g : games) {
      lczero::ChessBoard b(g.start_fen);
      (void)lczero::BoardToFen(b);
    }
  } catch (const lczero::Exception&) {
  }
  unlink(path.c_str());
  return 0;
}
