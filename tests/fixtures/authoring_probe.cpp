#include "visionrt/contracts/FunctionTool.h"
#include "visionrt/contracts/Module.h"

#include <cstdint>
#include <string>
#include <utility>
#include <variant>

namespace {

constexpr double kDefaultRadius = 18.0;

using namespace visionrt;

class MeasureAssistant final : public IEasyTouch
{
    static EncodedRegion circle(cv::Point2d pt)
    {
        return {double(RoiKind::Circle), pt.x, pt.y, kDefaultRadius};
    }

public:
    EasyTouchCapabilities capabilities() const override
    {
        return {
            EasyTouchProcessingSpec{{}, PortRef{PortStage::Inputs, 2}},
            {}
        };
    }

    EasyTouchPreview hover(const EasyTouchRequest &r) override
    {
        return {true, EasyTouchTone::Preview, "候选", {{EasyTouchTone::Preview, true, {circle(r.cursor)}}}};
    }

    EasyTouchCommit click(const EasyTouchRequest &r) override
    {
        return {
            true,
            EasyTouchTone::Good,
            "已选",
            EasyTouchRegionAction::Replace,
            {circle(r.cursor)},
            {{PortStage::Inputs, 3, 12.5},
                       {PortStage::Inputs, 4, std::string("dark_to_light")},
                       {PortStage::Init, 1, std::string("已选")}}
        };
    }
};

class MeasureProbe : public visionrt::IToolInstance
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

    visionrt::ToolStatus release() override
    {
        return {};
    }
};

class AssistedProbe final : public MeasureProbe
{
public:
    using EasyTouch = MeasureAssistant;
};

template<bool Click>
class ParameterAssistant final : public IEasyTouch
{
public:
    EasyTouchCapabilities capabilities() const override
    {
        return {EasyTouchProcessingSpec{.image = PortRef{PortStage::Inputs, 1}, .click = Click}, {}};
    }
    EasyTouchPreview hover(const EasyTouchRequest &) override { return {true, EasyTouchTone::Good, "参数提示"}; }
    EasyTouchCommit click(const EasyTouchRequest &) override
    {
        return {true, EasyTouchTone::Good, {}, EasyTouchRegionAction::None, {}, {{PortStage::Inputs, 3, 16.0}}};
    }
};
template<bool Click>
class ParameterProbe final : public MeasureProbe
{
public:
    using EasyTouch = ParameterAssistant<Click>;
};
visionrt::ToolStatus VT_CALL registerTools(visionrt::IToolRegistry &registry) noexcept
{
    if (auto status = registerClass<MeasureProbe>(registry, "ProbePlain"); !status)
        return status;
    if (auto status = registerClass<ParameterProbe<true>>(registry, "ProbeParamOnly"); !status) return status;
    if (auto status = registerClass<ParameterProbe<false>>(registry, "ProbeHoverOnly"); !status) return status;
    return registerClass<AssistedProbe>(registry, "ProbeMeasure");
}

const visionrt::ModuleApi g_api{visionrt::MODULE_ABI_MAJOR, sizeof(visionrt::ModuleApi), registerTools};
} // namespace

extern "C" VT_EXPORT const visionrt::ModuleApi *VT_CALL visiontoolsModuleApi() noexcept
{
    return &g_api;
}
