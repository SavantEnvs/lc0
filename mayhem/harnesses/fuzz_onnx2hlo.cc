// ONNX model to XLA HLO conversion, the `lc0 leela2onnx --hlo-text-output=... --hlo-proto-output=...`
// branch (src/tools/leela2onnx.cc): the input is parsed as an ONNX ModelProto with the generated
// onnx.pb.h parser, converted with ConvertOnnxToHlo (onnx2hlo.cc + hlo_builder.cc, shape inference
// and constant folding for every supported op), then printed with PrettyPrintHlo (print_hlo.cc) and
// serialized with OutputAsString, exactly as leela2onnx does with the model it embeds or converts.
// No state is kept across inputs: every object is local to one call.
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string_view>

#include "neural/xla/onnx2hlo.h"
#include "neural/xla/print_hlo.h"
#include "proto/onnx.pb.h"
#include "utils/exception.h"

using namespace lczero;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  try {
    pblczero::ModelProto onnx_model;
    onnx_model.ParseFromString(
        std::string_view(reinterpret_cast<const char*>(data), size));
    // Precondition of the format, not a crash filter: the ONNX IR spec (docs/IR.md, "Operator
    // Sets") requires every model to name the operator sets it uses, lc0's own ONNX builder always
    // writes one (src/neural/onnx/builder.cc:54), and ConvertOnnxToHlo reads opset_import(0)
    // unchecked (onnx2hlo.cc:512). A model without it is not an ONNX model; reject it.
    if (onnx_model.opset_import_size() == 0) return -1;
    // Batch size 1 keeps folded constants small; leela2onnx accepts 1..2048.
    auto hlo_result = ConvertOnnxToHlo(onnx_model, 1, Onnx2HloOptions{});
    std::ostringstream text;
    PrettyPrintHlo(hlo_result.hlo_module, {}, text);
    std::string proto = hlo_result.hlo_module.OutputAsString();
    (void)proto;
  } catch (const Exception&) {
    // lczero::Exception is lc0's deliberate rejection of bad input (main() prints it and
    // exits via abort()). Other std::exceptions are not caught: they are unvalidated
    // input reaching library code (e.g. vector::insert with bad bounds), an upstream bug.
  }
  return 0;
}
