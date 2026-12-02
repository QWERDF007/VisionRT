#include "AppController_p.h"
#include "log/LogService.h"
#include "ui/UiPreferences.h"

#include <QImage>
#include <algorithm>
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
    if (RegionView(record).kind() == RoiKind::Circle)
    {
        const auto        circle      = RegionView(record).circle();
        const auto       &m           = referenceToImage.m;
        const double      determinant = m[0] * m[4] - m[1] * m[3];
        const double      dx = cursor.x() - m[2], dy = cursor.y() - m[5];
        const cv::Point2d reference{(m[4] * dx - m[1] * dy) / determinant, (-m[3] * dx + m[0] * dy) / determinant};
        return cv::norm(reference - circle.center()) <= circle.radius() + margin / std::sqrt(std::abs(determinant));
    }
    const auto bounds = transformedRoiBounds(record, referenceToImage);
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
    const auto caps = registry.easyTouchCapabilities(tool->nameEn);
    if (trainingMode)
    {
        if (!caps.training || !training || !training->active())
            return {};
        const auto &spec = *caps.training;
        if (spec.dataset && training->datasetParameter() != spec.dataset->id)
            return {};
        const auto *field = spec.field ? workbench::port(training->recordParameters(), *spec.field) : nullptr;
        return EasyTouchTarget{field, PortStage::Train, {}, {}, spec.hover, spec.click, spec.append};
    }
    if (!caps.processing)
        return {};
    const auto &spec = *caps.processing;
    const auto *port = spec.target ? workbench::port(tool->inputs, spec.target->id) : nullptr;
    return EasyTouchTarget{port,
                           PortStage::Inputs,
                           spec.image ? spec.image : port->image,
                           spec.alignment ? spec.alignment : (port ? port->alignment : std::nullopt),
                           spec.hover,
                           spec.click,
                           spec.append};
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
        const auto image = *target->imageSource;
        if (image.stage == PortStage::Outputs)
        {
            context.source     = presentation.displaySnapshot(*node);
            context.sourcePort = image.id;
        }
        else
        {
            const auto &binding = node->stageBindings(image.stage).at(image.id);
            if (!effectiveSource(binding))
                return reject(QStringLiteral("请先连接上游图像"));
            context.source     = presentation.sharedSnapshot(binding.source->node);
            context.sourcePort = binding.source->port;
        }
        context.imageIndex = presentation.imageIndex();
        if (!context.source)
            return reject(QStringLiteral("请先运行上游图像节点"));
        const auto  it    = context.source->outputs.find(context.sourcePort);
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
    if ((!learn && !target->hover) || (learn && (!target->click || (append && !target->append))))
    {
        if (reason)
            *reason = append ? QStringLiteral("当前工具不支持 Ctrl 追加") : QStringLiteral("当前工具不支持点击");
        return {};
    }
    if (learn && !trainingMode && target->port && node.inputs.at(target->port->id).mode == BindingMode::Upstream)
    {
        if (reason)
            *reason = QStringLiteral("点选目标由上游提供");
        return {};
    }
    et.append     = append && target->append;
    et.imageIndex = trainingMode ? training->selected() : context->imageIndex;
    et.targetPort = target->port ? target->port->id : 0;
    et.cursor     = {point.x(), point.y()};
    if (trainingMode)
    {
        et.datasetPort = training->datasetParameter().value_or(0);
        et.image       = DataRef<Image>(Image{trainingAssistImage});
        if (target->port)
            if (const auto value = training->value(et.imageIndex, target->port->id))
                if (const auto *groups = shapeRegions(*value); groups && !groups->empty())
                    et.existingRegions = groups->front();
        for (const auto &port : effectiveTool()->trainParams)
            if (port.type.type != Type::TrainingSet)
                et.parameters[port.id] = node.trainParams.at(port.id).mode == BindingMode::Upstream
                                           ? presentation.resolvedValue(node, {PortStage::Train, port.id})
                                           : training->parameter(port.id).value_or(Missing{});
    }
    else
    {
        const auto &batch = std::get<DataRef<Image>>(context->source->outputs.at(context->sourcePort));
        et.image          = DataRef<Image>(Image{batch.get().at(context->imageIndex)}, {batch.owner()});
        if (target->alignment)
        {
            const auto raw   = presentation.resolvedValue(node, *target->alignment);
            const auto slice = alignmentSlice(raw, context->imageIndex, batch.get().size());
            if (!slice)
            {
                if (reason)
                    *reason = QStringLiteral("对齐参数缺失或矩阵批次无效");
                return {};
            }
            et.alignment = *slice;
        }
        for (const auto &port : effectiveTool()->inputs)
            if (port.id != kUpstreamStatusPort && port.type.type != Type::Image && port.type.type != Type::TrainingSet)
                et.parameters[port.id] = resolvedInput(node, port.id);
        if (const auto snapshot = presentation.displaySnapshot(node);
            snapshot && !snapshot->training && snapshot->executionRevision == node.executionRevision)
            for (const auto &[id, value] : snapshot->outputs)
                if (!std::holds_alternative<DataRef<Image>>(value))
                    et.outputs.emplace(id, value);
        if (target->port)
        {
            const auto &value = et.parameters.at(target->port->id);
            if (const auto *groups = shapeRegions(value); groups && !groups->empty())
            {
                if (groups->size() == 1)
                    et.existingRegions = groups->front();
                else if (size_t(et.imageIndex) < groups->size())
                    et.existingRegions = groups->at(et.imageIndex);
            }
        }
    }
    if (!et.append)
        for (const auto &region : et.existingRegions)
            if (nearCursor(region, et.alignment, point, 8.0))
                et.seedRegions.push_back(region);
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
    if (!outcome.valid)
    {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("未找到有效目标：") + outcome.quality);
        return;
    }
    const auto target = easyTouchTarget();
    if (!target)
        return;
    const auto &node  = *currentNode();
    std::vector<LiteralWrite> writes;
    if (outcome.action != EasyTouchRegionAction::None)
    {
        const auto index = size_t(outcome.context.imageIndex);
        ROI        placed;
        if (const auto *regions = shapeRegions(node.inputs.at(target->port->id).literal))
            placed = *regions;
        const auto &batch = std::get<DataRef<Image>>(outcome.context.source->outputs.at(outcome.context.sourcePort));
        if (placed.size() == 1 && batch.get().size() > 1)
            placed.resize(batch.get().size(), placed.front());
        if (index >= placed.size())
            placed.resize(index + 1);
        if (outcome.action == EasyTouchRegionAction::Append)
            placed[index].insert(placed[index].end(), outcome.candidate.begin(), outcome.candidate.end());
        else
            placed[index] = outcome.candidate;
        writes.push_back({PortStage::Inputs, target->port->id, shapeValue(target->port->type.type, std::move(placed))});
    }
    for (const auto &s : outcome.suggestions) writes.push_back({s.stage, s.port, s.value});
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
    if (assistOverlays.empty() && assistMessage.isEmpty())
        return;
    assistOverlays.clear();
    assistMessage.clear();
    assistTone = EasyTouchTone::Preview;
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
    const auto spec      = enabled ? easyTouchTarget() : std::nullopt;
    const bool append    = spec && spec->append;
    const bool changed   = assistEnabled != enabled || assistDisabledReason != reason || assistAppend != append;
    assistAppend         = append;
    assistEnabled        = enabled;
    assistDisabledReason = reason;
    if (!enabled && assist)
        assist->invalidate();
    if (assistPreviewContext && !assistContextCurrent(*assistPreviewContext))
        clearAssistPreview();
    if (auto *viewport = presentation.viewport())
        viewport->setAssistCapabilities(enabled, spec && spec->hover, spec && spec->click);
    if (!changed)
        return;
    if (!enabled && easyTouchEnabled && !reason.isEmpty())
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
    for (const auto &layer : impl_->assistOverlays)
        for (const auto &record : layer.regions)
        {
            QVariantList values;
            for (const auto value : record) values.push_back(value);
            rows.push_back(values);
        }
    return rows;
}

QString AppController::assistHoverText() const
{
    return impl_->assistMessage;
}

int AppController::assistHoverTone() const
{
    return int(impl_->assistTone);
}

bool AppController::assistSupportsAppend() const
{
    return impl_->assistAppend;
}

bool AppController::assistHover(double x, double y, bool append)
{
    if (!impl_->assistRequestsAllowed() || !impl_->assistEnabled)
        return false;
    QString reason;
    auto    request = impl_->assistRequest(false, append, QPointF(x, y), &reason);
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
