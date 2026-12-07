// Syzygy tablebase harness: SyzygyTablebase::init on a directory holding a WDL table and a
// DTZ table built from the input (the loader picks tables by file name, mmaps them and parses
// the headers / pairs data), then probe_wdl, probe_dtz and root_probe, which decode the
// compressed tables. This is what the UCI `SyzygyPath` option + `go` reach.
//
// Input layout: a 4-byte little-endian length N, then N bytes of `.rtbw` (WDL) data, then the
// rest as `.rtbz` (DTZ) data, written as KQvK.rtbw / KQvK.rtbz. The two files carry different
// magics (init_table checks kMagic[type]), so they must be separate byte ranges.
//
// Every WDL probe runs before any DTZ probe: a table that fails to load is dropped from the
// hash (tb_hash_[idx].ptr = nullptr), so a failed DTZ load must not hide the remaining WDL
// probes. A fresh SyzygyTablebase is built per input; the files and the private temp dir
// under $TMPDIR are removed after each run.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "chess/board.h"
#include "chess/position.h"
#include "syzygy/syzygy.h"
#include "utils/exception.h"

using namespace lczero;

namespace {
bool WriteFile(const std::string& path, const uint8_t* data, size_t size) {
  FILE* f = fopen(path.c_str(), "wb");
  if (!f) return false;
  bool ok = size == 0 || fwrite(data, 1, size, f) == size;
  fclose(f);
  return ok;
}

const char* kTables[] = {"KQvK"};
const char* kFens[] = {"8/8/8/4k3/8/8/8/KQ6 w - - 0 1",   // KQvK
                       "7k/8/8/8/8/8/1Q6/K7 b - - 0 1",   // KQvK, loser to move
                       "8/8/8/3k4/8/8/8/K5Q1 w - - 0 1"};
}  // namespace

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  InitializeMagicBitboards();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 4) return -1;
  const size_t wdl_size = size_t(data[0]) | size_t(data[1]) << 8 |
                          size_t(data[2]) << 16 | size_t(data[3]) << 24;
  if (wdl_size > size - 4) return -1;
  const uint8_t* wdl_data = data + 4;
  const uint8_t* dtz_data = wdl_data + wdl_size;
  const size_t dtz_size = size - 4 - wdl_size;

  const char* tmp = getenv("TMPDIR");
  std::string dir = std::string(tmp && *tmp ? tmp : "/tmp") + "/lc0_tb_XXXXXX";
  if (!mkdtemp(dir.data())) return 0;
  std::vector<std::string> files;
  bool ok = true;
  for (const char* t : kTables) {
    files.push_back(dir + "/" + t + ".rtbw");
    ok = ok && WriteFile(files.back(), wdl_data, wdl_size);
    files.push_back(dir + "/" + t + ".rtbz");
    ok = ok && WriteFile(files.back(), dtz_data, dtz_size);
  }
  if (ok) {
    try {
      SyzygyTablebase tb;
      if (tb.init(dir) && tb.max_cardinality() >= 3) {
        std::vector<Position> positions;
        for (const char* fen : kFens) positions.push_back(Position::FromFen(fen));
        for (const Position& pos : positions) {
          ProbeState state;
          (void)tb.probe_wdl(pos, &state);
        }
        for (const Position& pos : positions) {
          ProbeState state;
          (void)tb.probe_dtz(pos, &state);
        }
        for (const Position& pos : positions) {
          std::vector<Move> safe_moves;
          (void)tb.root_probe(pos, false, false, &safe_moves);
        }
      }
    } catch (const Exception&) {
    }
  }
  for (const std::string& f : files) unlink(f.c_str());
  rmdir(dir.c_str());
  return 0;
}
