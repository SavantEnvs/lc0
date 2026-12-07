// Leela weights to ONNX conversion, `lc0 leela2onnx --input=FILE --output=OUT`: LoadWeightsFromFile, then ConvertWeightsToOnnx (network_legacy.cc layer decoding, onnx/converter.cc graph building with sizes taken from the file).
// The tool is driven exactly as `lc0 leela2onnx` drives it: CommandLine::Init with
// --input=<the fuzz input> --output=<scratch file>, then ConvertLeelaToOnnx(), which parses its
// flags with OptionsParser and reads/writes those files. Both files live under $TMPDIR and
// are removed after each run; CommandLine::Init resets the global argument list per input.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "tools/leela2onnx.h"
#include "utils/commandline.h"
#include "utils/exception.h"

using namespace lczero;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const char* tmp = getenv("TMPDIR");
  const std::string base = std::string(tmp && *tmp ? tmp : "/tmp");
  std::string in = base + "/lc0_leela2onnx_in_XXXXXX";
  int fd = mkstemp(in.data());
  if (fd < 0) return 0;
  size_t off = 0;
  while (off < size) {
    ssize_t k = write(fd, data + off, size - off);
    if (k <= 0) break;
    off += k;
  }
  close(fd);
  std::string out = base + "/lc0_leela2onnx_out_XXXXXX";
  fd = mkstemp(out.data());
  if (fd >= 0) {
    close(fd);
    const std::string in_flag = "--input=" + in;
    const std::string out_flag = "--output=" + out;
    const char* argv[] = {"lc0", in_flag.c_str(), out_flag.c_str()};
    try {
      CommandLine::Init(3, argv);
      ConvertLeelaToOnnx();
    } catch (const Exception&) {
      // lczero::Exception is lc0's deliberate rejection of bad input (main() prints it and
      // exits via abort()). Other std::exceptions are not caught: they are unvalidated
      // input reaching library code (e.g. vector::insert with bad bounds), an upstream bug.
    }
    unlink(out.c_str());
  }
  unlink(in.c_str());
  return 0;
}
