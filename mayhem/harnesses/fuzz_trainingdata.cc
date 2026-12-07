// Training-data chunk harness: the rescorer's per-file decode path (rescorer.cc ReadFile +
// ProcessAndValidateFileData): TrainingDataReader::ReadChunk (gzip/raw, V3..V7 record
// upgrading), PlanesFromTrainingData, DecodeMoveFromInput on consecutive records, and
// PopulateBoard on the first record. Input goes to a private temp file under $TMPDIR.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

#include "chess/board.h"
#include "neural/decoder.h"
#include "trainingdata/reader.h"
#include "utils/exception.h"

using namespace lczero;

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  InitializeMagicBitboards();
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const char* tmp = getenv("TMPDIR");
  std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/lc0_chunk_XXXXXX";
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
    std::vector<V6TrainingData> contents;
    {
      TrainingDataReader reader(path);
      V6TrainingData chunk;
      while (reader.ReadChunk(&chunk)) contents.push_back(chunk);
    }
    for (size_t i = 1; i < contents.size(); i++) {
      Move m = DecodeMoveFromInput(PlanesFromTrainingData(contents[i]),
                                   PlanesFromTrainingData(contents[i - 1]));
      m.Flip();
    }
    if (!contents.empty()) {
      ChessBoard board;
      int rule50 = 0, gameply = 0;
      PopulateBoard(static_cast<pblczero::NetworkFormat::InputFormat>(
                        contents[0].input_format),
                    PlanesFromTrainingData(contents[0]), &board, &rule50,
                    &gameply);
      (void)BoardToFen(board);
    }
  } catch (const Exception&) {
  }
  unlink(path.c_str());
  return 0;
}
