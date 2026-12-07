// Config file + option parsing harness: the `lc0 --config=FILE` path. The input is the config
// file; CommandLine::Init + ConfigFile::Init read it (one flag per line, comments, `--` added),
// and OptionsParser::ProcessAllFlags parses every flag against the engine's real option set
// (engine, classic search, backend options: typed values, ranges, choices, per-context
// sub-dicts). The backend-opts value is then parsed by OptionsDict::AddSubdictFromString, as
// the backend factory does. CommandLine/ConfigFile keep static argument vectors; both are
// cleared by their Init() on every input.
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "engine.h"
#include "neural/shared_params.h"
#include "search/classic/params.h"
#include "utils/commandline.h"
#include "utils/configfile.h"
#include "utils/exception.h"
#include "utils/optionsdict.h"
#include "utils/optionsparser.h"

using namespace lczero;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const char* tmp = getenv("TMPDIR");
  std::string path = std::string(tmp && *tmp ? tmp : "/tmp") + "/lc0_config_XXXXXX";
  int fd = mkstemp(path.data());
  if (fd < 0) return 0;
  size_t off = 0;
  while (off < size) {
    ssize_t n = write(fd, data + off, size - off);
    if (n <= 0) break;
    off += n;
  }
  close(fd);
  const std::string flag = "--config=" + path;
  const char* argv[] = {"lc0", flag.c_str()};
  try {
    CommandLine::Init(2, argv);
    OptionsParser options;
    ConfigFile::PopulateOptions(&options);
    Engine::PopulateOptions(&options);
    classic::SearchParams::Populate(&options);
    SharedBackendParams::Populate(&options);
    if (ConfigFile::Init() && options.ProcessAllFlags()) {
      const OptionsDict& dict = options.GetOptionsDict();
      OptionsDict backend;
      backend.AddSubdictFromString(
          dict.Get<std::string>(SharedBackendParams::kBackendOptionsId));
      (void)options.ListOptionsUci();
    }
  } catch (const Exception&) {
  }
  unlink(path.c_str());
  return 0;
}
