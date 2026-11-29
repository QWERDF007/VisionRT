#include "AppController_p.h"
#include "core/InputNormalizer.h"
#include "core/ToolValueValidation.h"
#include "core/ValueJson.h"
#include "log/LogService.h"
#include "ui/UiPreferences.h"

#include <QImage>
#include <algorithm>
#include <atomic>
#include <utility>

namespace visionrt {
namespace {

// Only the seed the user is pointing at may steer the candidate. Passing the whole group would let
// a distant ROI hijack a click on empty space, which is exactly what point-and-click must avoid.
// Seeds are stored in reference coordinates while the cursor lives in the current image, so the
// comparison happens in one frame: the record is mapped through the per-image alignment first.
bool nearCursor(std::span<const double> record, const Affine2D &referenceToImage, const QPointF &cursor,
                double margin)
{
    if (record.size() < 3)
        return false;
    std::array<cv::Point2d, 2> bounds{};
    try
    {
        bounds = transformedRoiBounds(record, referenceToImage);
    }
    catch (const ContractError &error)
    {
        // A singular or non-finite alignment has no image for the seed, so "not under the cursor"
        // is the only honest answer. Report it once: a project whose alignment collapses would
        // otherwise look like point-and-click silently ignoring the click.
        static std::atomic_bool reported{false};
        if (!reported.exchange(true))
            LogService::write(LogLevel::Warn, LogSource::Ui, std::string("智能点选：对齐矩阵不可用：") + error.what());
        return false;
    }
    if (RegionView(record).kind() == RoiKind::Circle)
    {
        const auto        circle      = RegionView(record).circle();
        const auto       &m           = referenceToImage.m;
        const double      determinant = m[0] * m[4] - m[1] * m[3];
        const double      dx = cursor.x() - m[2], dy = cursor.y() - m[5];
        const cv::Point2d reference{(m[4] * dx - m[1] * dy) / determinant, (-m[3] * dx + m[0] * dy) / determinant};
        return cv::norm(reference - circle.center()) <= circle.radius() + margin / std::sqrt(std::abs(determinant));
    }
    return cursor.x() >= bounds[0].x - margin && cursor.x() <= bounds[1].x + margin
        && cursor.y() >= bounds[0].y - margin && cursor.y() <= bounds[1].y + margin;
}

std::optional<Affine2D> alignmentSlice(const PortValue &value, int index, std::size_t imageCount)
{
    const auto *array = std::get_if<Array>(&value);
    if (!array) return std::nullopt;
    try { return alignmentsFromArray(*array, imageCount).at(static_cast<std::size_t>(index)); }
    catch (const ContractError &) { return std::nullopt; }
}

} // namespace

std::optional<AppController::Impl::EasyTouchTarget> AppController::Impl::easyTouchTarget() const
{
    const auto *tool = effectiveTool();
    if (!tool)
        return std::nullopt;
    if (trainingMode)
    {
        if (!training || !training->active() || !training->datasetParameter() || !training->roiParameter())
            return std::nullopt;
        const auto *field = workbench::port(training->recordParameters(), *training->roiParameter());
        if (!field || !field->easyTouch || !isShapeType(field->type.type))
            return std::nullopt;
        return EasyTouchTarget{field, PortStage::Train, std::nullopt};
    }
    for (const auto &port : tool->inputs)
    {
        if (!port.easyTouch)
            continue;
        if (!isShapeType(port.type.type) || !port.image || port.image->stage != PortStage::Inputs)
            return std::nullopt;
        const auto *imagePort = workbench::port(tool->inputs, port.image->id);
        if (!imagePort || imagePort->type.type != Type::Image)
            return std::nullopt;
        return EasyTouchTarget{&port, PortStage::Inputs, port.image->id};
    }
    return std::nullopt;
}

std::optional<AssistContext> AppController::Impl::assistContext(QString *reason) const
{
    const auto reject = [reason](QString text) -> std::optional<AssistContext>
    {
        if (reason)
            *reason = std::move(text);
        return {};
    };
    const auto *node   = currentNode();
    const auto *tool   = effectiveTool();
    const auto  target = easyTouchTarget();
    if (!node || !tool || !target)
        return reject(QStringLiteral("当前参数未配置智能点选"));
    if (!easyTouchEnabled)
        return reject(QStringLiteral("智能点选已关闭"));
    if (!assistRequestsAllowed())
        return reject(QStringLiteral("运行或管理操作期间暂不可用智能点选"));
    const auto availability = registry.availability(tool->nameEn);
    if (availability.state != ToolAvailability::Available)
        return reject(workbench::q(availability.status.message));
    AssistContext context{projectEpoch, generation, flow.toStdString(), node->id, node->executionRevision};
    if (trainingMode)
    {
        if (!training || !training->active() || training->selected() < 0 || trainingAssistImage.empty())
            return reject(QStringLiteral("请先加入训练参考图"));
        context.trainingSerial = trainingSerial;
        context.trainingRecord = training->selected();
    }
    else
    {
        const auto binding = node->inputs.find(*target->imageSource);
        if (binding == node->inputs.end() || !effectiveSource(binding->second))
            return reject(QStringLiteral("请先连接上游图像"));
        context.source     = presentation.sharedSnapshot(binding->second.source->node);
        context.imageIndex = presentation.imageIndex();
        if (!context.source)
            return reject(QStringLiteral("请先运行上游图像节点"));
        const auto  it    = context.source->outputs.find(binding->second.source->port);
        const auto *batch = it == context.source->outputs.end() ? nullptr : std::get_if<DataRef<Image>>(&it->second);
        if (!batch || context.imageIndex < 0 || static_cast<size_t>(context.imageIndex) >= batch->get().size())
            return reject(QStringLiteral("当前图像尚未运行"));
    }
    return context;
}

bool AppController::Impl::assistContextCurrent(const AssistContext &context) const
{
    const auto current = assistContext(nullptr);
    return current && *current == context;
}

std::optional<AssistRequest> AppController::Impl::assistRequest(bool learn, bool append, const QPointF &point,
                                                                QString *reason) const
{
    const auto context = assistContext(reason);
    if (!context)
        return {};
    const auto target = easyTouchTarget();
    if (!target)
        return {};
    const auto      &node = *currentNode();
    AssistRequest    request;
    request.context = *context;
    request.learn   = learn;
    request.append  = append;
    EasyTouchRequest et;
    et.stage      = target->stage;
    et.targetPort = target->port->id;
    et.cursor     = {point.x(), point.y()};
    if (trainingMode)
    {
        et.datasetPort = *training->datasetParameter();
        et.image       = DataRef<Image>(Image{trainingAssistImage});
        if (append)
            et.seedRegions = training->regions(training->selected());
    }
    else
    {
        const auto &input = node.inputs.at(*target->imageSource);
        const auto &batch = std::get<DataRef<Image>>(context->source->outputs.at(input.source->port));
        et.image          = DataRef<Image>(Image{batch.get().at(context->imageIndex)}, {batch.owner()});
        if (target->port->alignment)
        {
            const auto raw   = resolvedInput(node, target->port->alignment->id);
            const auto slice = alignmentSlice(raw, context->imageIndex, batch.get().size());
            if (!slice)
            {
                if (reason)
                    *reason = QStringLiteral("对齐参数缺失或矩阵批次无效");
                return {};
            }
            et.alignment = *slice;
        }
        const auto binding = node.inputs.find(target->port->id);
        if (learn && (binding == node.inputs.end() || binding->second.mode == BindingMode::Upstream))
        {
            if (reason)
                *reason = QStringLiteral("点选目标由上游提供");
            return {};
        }
        if (!append)
        {
            const auto  value = resolvedInput(node, target->port->id);
            const auto *all   = shapeRegions(value);
            if (all && !all->empty()
                && (all->size() == 1 || static_cast<size_t>(context->imageIndex) < all->size()))
            {
                const auto index = all->size() == 1 ? 0 : static_cast<size_t>(context->imageIndex);
                for (const auto &region : all->at(index))
                    if (nearCursor(region, et.alignment, point, 8.0))
                        et.seedRegions.push_back(region);
            }
        }
    }
    request.easyTouch = std::move(et);
    return request;
}

void AppController::Impl::applyAssistOutcome(const AssistOutcome &outcome)
{
    if (!assistContextCurrent(outcome.context))
    {
        clearAssistPreview();
        return;
    }
    if (trainingMode)
    {
        applyTrainingAssist(outcome);
        return;
    }
    clearAssistPreview();
    if (!outcome.valid || outcome.proposal.empty() || outcome.proposal.front().empty())
    {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("未找到有效目标：") + outcome.quality);
        return;
    }
    const auto target = easyTouchTarget();
    if (!target)
        return;
    const auto &node  = *currentNode();
    const auto *tool  = effectiveTool();
    const auto  index = static_cast<size_t>(outcome.context.imageIndex);
    const auto &old   = node.inputs.at(target->port->id).literal;
    ROI         placed;
    if (const auto *existing = shapeRegions(old))
        placed = *existing;
    if (placed.size() == 1 && index > 0)
    {
        const auto &input = node.inputs.at(*target->imageSource);
        const auto &batch = std::get<DataRef<Image>>(outcome.context.source->outputs.at(input.source->port));
        placed.resize(batch.get().size(), placed.front());
    }
    const bool hasPrior = index < placed.size() && !placed[index].empty();
    if (index >= placed.size())
        placed.resize(index + 1);
    if (!outcome.append)
        placed[index].clear();
    const auto &newRegions = outcome.proposal.front();
    placed[index].insert(placed[index].end(), newRegions.begin(), newRegions.end());
    std::vector<LiteralWrite> writes{
        {PortStage::Inputs, target->port->id, shapeValue(target->port->type.type, std::move(placed))}
    };
    for (const auto &suggestion : outcome.suggestions)
    {
        const auto *ports = suggestion.stage == PortStage::Init    ? &tool->initParams
                          : suggestion.stage == PortStage::Train   ? &tool->trainParams
                          : suggestion.stage == PortStage::Inputs  ? &tool->inputs
                                                                   : nullptr;
        const auto *param = ports ? workbench::port(*ports, suggestion.port) : nullptr;
        try
        {
            if (!param)
                throw ContractError("定位建议引用了未知参数：" + portLabel(suggestion.port));
            if (isMissing(suggestion.value))
                throw ContractError("定位算法未提供参数：" + param->nameZh);
            validateToolValue(*param, suggestion.value);
            const auto &bindings = node.stageBindings(suggestion.stage);
            const auto  binding  = bindings.find(suggestion.port);
            if (binding == bindings.end() || binding->second.mode == BindingMode::Upstream)
                throw ContractError("建议参数由上游提供：" + param->nameZh);
        }
        catch (const ContractError &error)
        {
            LogService::write(LogLevel::Warn, LogSource::Ui, QString::fromUtf8(error.what()));
            return;
        }
        if (outcome.append && hasPrior)
        {
            const auto *current    = &node.stageBindings(suggestion.stage).at(suggestion.port).literal;
            bool        compatible = equalValues(*current, suggestion.value);
            if (suggestion.limit != SuggestionLimit::Exact)
            {
                const auto compare = [&](auto currentNumber, auto suggestedNumber)
                {
                    return suggestion.limit == SuggestionLimit::Minimum ? currentNumber >= suggestedNumber
                                                                        : currentNumber <= suggestedNumber;
                };
                compatible = false;
                if (const auto *number = std::get_if<std::int32_t>(current))
                {
                    if (const auto *suggested = std::get_if<std::int32_t>(&suggestion.value))
                        compatible = compare(*number, *suggested);
                }
                else if (const auto *realNumber = std::get_if<double>(current))
                {
                    if (const auto *suggested = std::get_if<double>(&suggestion.value))
                        compatible = compare(*realNumber, *suggested);
                }
            }
            if (!compatible)
            {
                LogService::write(
                    LogLevel::Warn, LogSource::Ui,
                    QStringLiteral("候选与共享参数 %1 冲突：当前 %2，建议 %3")
                        .arg(QString::fromStdString(param->nameZh), ValueJson::text(*current, param->type),
                             ValueJson::text(suggestion.value, param->type)));
                return;
            }
            continue;
        }
        writes.push_back({suggestion.stage, suggestion.port, suggestion.value});
    }
    try
    {
        if (editor.setLiteralWrites(flow.toStdString(), node.id, writes))
            changed();
    }
    catch (const ContractError &e)
    {
        LogService::write(LogLevel::Warn, LogSource::Ui, QString::fromUtf8(e.what()));
    }
}

void AppController::Impl::clearAssistPreview()
{
    assistPreviewContext.reset();
    if (assistPreviewRois.empty())
        return;
    assistPreviewRois.clear();
    if (auto *viewport = presentation.viewport())
        viewport->setAssistPreview({});
    emit q->assistChanged();
}

bool AppController::Impl::assistRequestsAllowed() const
{
    return easyTouchEnabled && editingAllowed() && (!roiSession.active() || trainingMode) && readsAllowed();
}

void AppController::Impl::publishAssistState(bool enabled, const QString &reason)
{
    const bool changed   = assistEnabled != enabled || assistDisabledReason != reason;
    assistEnabled        = enabled;
    assistDisabledReason = reason;
    if (!enabled && assist)
        assist->invalidate();
    if (assistPreviewContext && !assistContextCurrent(*assistPreviewContext))
        clearAssistPreview();
    if (auto *viewport = presentation.viewport())
        viewport->setAssistActive(enabled);
    if (!changed)
        return;
    if (enabled)
        LogService::write(LogLevel::Info, LogSource::Ui,
                          trainingMode ? QStringLiteral("智能点选：单击替换训练区域，Ctrl+单击追加")
                                       : QStringLiteral("智能点选：移动鼠标预选，单击替换，Ctrl+单击追加，Esc 取消"));
    else if (easyTouchEnabled && !reason.isEmpty())
        LogService::write(LogLevel::Info, LogSource::Ui, reason);
    emit q->assistChanged();
}

void AppController::Impl::refreshAssist()
{
    if (pendingTraining)
        return;
    QString    reason;
    const auto context = assistContext(&reason);
    if (context)
    {
        const auto *tool = effectiveTool();
        if (assistToolId != tool->nameEn || assist->helperId() != tool->nameEn)
        {
            assist->configure(std::make_shared<const ToolRegistry>(registry), *tool);
            assistToolId = tool->nameEn;
        }
    }
    publishAssistState(context.has_value(), reason);
}

bool AppController::assistActive() const
{
    return impl_->assistEnabled && impl_->assistRequestsAllowed();
}

bool AppController::easyTouchEnabled() const
{
    return impl_->easyTouchEnabled;
}

void AppController::setEasyTouchEnabled(bool enabled)
{
    if (impl_->easyTouchEnabled == enabled || impl_->operations.isClosing())
        return;
    impl_->easyTouchEnabled = enabled;
    if (!UiPreferences::setEasyTouchEnabled(enabled))
        impl_->report(QStringLiteral("无法写入界面设置，智能点选开关只在本次运行生效：") + UiPreferences::path());
    if (!enabled && !impl_->pendingTraining)
    {
        // Drop the preview and every queued/in-flight request, then release the persistent
        // helper off the GUI thread. Committed ROI and recommended parameters stay untouched.
        impl_->clearAssistPreview();
        if (impl_->assist)
        {
            impl_->assist->cancel();
            impl_->assist->releaseSession();
        }
    }
    LogService::write(LogLevel::Info, LogSource::Ui,
                      enabled ? QStringLiteral("智能点选已开启") : QStringLiteral("智能点选已关闭"));
    impl_->refreshAssist();
    emit assistChanged();
}

bool AppController::assistAvailable() const
{
    return impl_->assistEnabled && impl_->easyTouchEnabled;
}

QString AppController::assistDisabledReason() const
{
    return impl_->assistDisabledReason;
}

QVariantList AppController::assistPreview() const
{
    QVariantList rows;
    for (const auto &group : impl_->assistPreviewRois)
        for (const auto &record : group)
        {
            QVariantList values;
            for (const auto value : record) values.push_back(value);
            rows.push_back(values);
        }
    return rows;
}

bool AppController::assistHover(double x, double y)
{
    if (!impl_->assistRequestsAllowed() || !impl_->assistEnabled)
        return false;
    QString reason;
    auto    request = impl_->assistRequest(false, false, QPointF(x, y), &reason);
    if (!request)
    {
        impl_->clearAssistPreview();
        return false;
    }
    impl_->assist->request(std::move(*request));
    return true;
}

bool AppController::assistClick(double x, double y, bool append)
{
    if (!impl_->assistRequestsAllowed() || !impl_->assistEnabled)
    {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("当前状态不可用智能点选"));
        return false;
    }
    QString reason;
    auto    request = impl_->assistRequest(true, append, QPointF(x, y), &reason);
    if (!request)
    {
        if (!reason.isEmpty())
            LogService::write(LogLevel::Warn, LogSource::Ui, reason);
        return false;
    }
    impl_->clearAssistPreview();
    if (!impl_->assist->request(std::move(*request)))
    {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("正在识别上一个候选，请稍候"));
        return false;
    }
    return true;
}

void AppController::assistCancel()
{
    if (impl_->pendingTraining)
        return;
    if (impl_->assist)
        impl_->assist->cancel();
    impl_->clearAssistPreview();
}
} // namespace visionrt
