// A pair of tools whose only purpose is to prove that the workbench binds a declared capability by
// what the declaration says, not by a tool name or a fixed port number. The business tool uses
// business numbers the production tools never use for the same roles, and the helper answers on
// 30..35 instead of the legacy 2..5.
#include "visionrt/contracts/Module.h"

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace {

constexpr double kDefaultRadius = 18.0;

class MeasureProbe final : public visionrt::IToolInstance
{
public:
    visionrt::ToolStatus initialize(const visionrt::ToolConfiguration &) override
    {
        return {};
    }

    visionrt::ToolResult execute(const visionrt::Values &) override
    {
        visionrt::Values outputs;
        outputs.emplace(2, static_cast<std::int32_t>(1));
        outputs.emplace(3, visionrt::Circle::fromEncoded(visionrt::ROI{}));
        return visionrt::toolResult(std::move(outputs), {0, "ok"});
    }

    visionrt::EasyTouchResult easyTouch(const visionrt::EasyTouchRequest &request) override
    {
        visionrt::EasyTouchResult result;
        const auto                center = request.cursor;
        const visionrt::EncodedRegion region{static_cast<double>(visionrt::RoiKind::Circle), center.x, center.y,
                                             kDefaultRadius};
        result.valid     = true;
        result.message   = "候选";
        result.preview   = {region};
        result.candidate = {region};
        result.suggestions.push_back({visionrt::PortStage::Inputs, 3, center.x > 240 ? 5000.0 : 12.5});
        result.suggestions.push_back({visionrt::PortStage::Inputs, 4, std::string("dark_to_light")});
        result.suggestions.push_back({visionrt::PortStage::Init, 1, std::string("已选")});
        return result;
    }

    visionrt::ToolStatus release() override
    {
        return {};
    }
};

visionrt::IToolInstance *VT_CALL createMeasure(visionrt::ToolStatus *status) noexcept
{
    if (status)
        *status = {};
    return new MeasureProbe();
}

void VT_CALL destroy(visionrt::IToolInstance *instance) noexcept
{
    delete instance;
}

visionrt::ToolStatus VT_CALL registerTools(visionrt::IToolRegistry &registry) noexcept
{
    return registry.add({"ProbeMeasure", createMeasure, destroy});
}

const visionrt::ModuleApi g_api{visionrt::MODULE_ABI_MAJOR, sizeof(visionrt::ModuleApi), registerTools};
} // namespace

extern "C" VT_EXPORT const visionrt::ModuleApi *VT_CALL visiontoolsModuleApi() noexcept
{
    return &g_api;
}
