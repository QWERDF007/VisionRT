#pragma once

#include "core/Export.h"

#include "core/ToolDefinition.h"

#include <string>
#include <vector>

namespace visionrt {

enum class ValueCompleteness { Complete, Draft };
VISIONRT_CORE_API void validateToolValue(const PortDefinition &port, const PortValue &value,
                                         ValueCompleteness completeness = ValueCompleteness::Complete);
VISIONRT_CORE_API void validateToolOutput(const PortDefinition &port, const PortValue &value, const ToolStatus &status);
VISIONRT_CORE_API void validateToolValues(const std::vector<PortDefinition> &ports, const Values &values);

// Requires every business output on successful execute; during training, omitted outputs stay Missing
// while present outputs are type-validated. Derives ToolStatus without rewriting messages.
VISIONRT_CORE_API ToolStatus validateToolExecution(const std::vector<PortDefinition> &ports, Values &outputs,
                                                   const std::string &detail, bool training = false);

} // namespace visionrt
