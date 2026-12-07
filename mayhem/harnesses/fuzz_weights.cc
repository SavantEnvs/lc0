// Network weights file harness: LoadWeightsFromFile (gzip/raw input, hand-rolled protobuf
// parser for pblczero::Net, legacy text weights, FixOlderWeightsFile), the loader used by every
// backend and by `lc0 describenet -w FILE`. The input is written to a private temp file under
// $TMPDIR (the loader takes a path), which is removed after each run.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "neural/loader.h"
#include "utils/exception.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const char* tmp = getenv("TMPDIR");
  std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/lc0_weights_XXXXXX";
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
    lczero::WeightsFile w = lczero::LoadWeightsFromFile(path);
    (void)w.OutputAsString();
  } catch (const lczero::Exception&) {
  }
  unlink(path.c_str());
  return 0;
}
