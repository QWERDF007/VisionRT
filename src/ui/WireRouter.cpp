#include "ui/WireRouter.h"

#include <libavoid/libavoid.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <tuple>

namespace visionrt {

namespace {
bool validOrthogonalRoute(const Avoid::Polygon &path, const std::map<NodeId, QRectF> &rectangles)
{
    if (path.size() < 2)
        return false;
    for (std::size_t index = 1; index < path.size(); ++index)
    {
        const QPointF start(path.ps[index - 1].x, path.ps[index - 1].y);
        const QPointF finish(path.ps[index].x, path.ps[index].y);
        if (!std::isfinite(start.x()) || !std::isfinite(start.y()) || !std::isfinite(finish.x())
            || !std::isfinite(finish.y()))
            return false;
        const bool vertical   = std::abs(start.x() - finish.x()) <= 1e-6;
        const bool horizontal = std::abs(start.y() - finish.y()) <= 1e-6;
        if (!vertical && !horizontal)
            return false;
        for (const auto &[id, rectangle] : rectangles)
        {
            (void)id;
            const auto inner = rectangle.adjusted(0.001, 0.001, -0.001, -0.001);
            if (inner.isEmpty())
                continue;
            if (vertical && start.x() > inner.left() && start.x() < inner.right()
                && std::min(start.y(), finish.y()) < inner.bottom()
                && std::max(start.y(), finish.y()) > inner.top())
                return false;
            if (horizontal && start.y() > inner.top() && start.y() < inner.bottom()
                && std::min(start.x(), finish.x()) < inner.right()
                && std::max(start.x(), finish.x()) > inner.left())
                return false;
        }
    }
    return true;
}

bool isControlOnlyEdge(const std::vector<PortRelation> &ports)
{
    return !ports.empty() && std::all_of(ports.begin(), ports.end(), [](const PortRelation &relation)
    {
        return relation.target.stage == PortStage::Inputs && isReservedPort(PortStage::Inputs, relation.target.port);
    });
}
} // namespace

struct WireRouter::Impl
{
    std::vector<NodeBounds>   nodes;
    std::vector<PortRelation> relations;
    std::vector<RoutedWire>   routes;
};

WireRouter::WireRouter() : impl_(std::make_unique<Impl>())
{
}
WireRouter::~WireRouter() = default;

const std::vector<RoutedWire> &WireRouter::route(std::span<const NodeBounds> nodes,
                                               std::span<const PortRelation> relations)
{
    if (std::ranges::equal(nodes, impl_->nodes) && std::ranges::equal(relations, impl_->relations))
        return impl_->routes;
    Avoid::Router router(Avoid::OrthogonalRouting);
    router.setRoutingParameter(Avoid::shapeBufferDistance, 8);
    router.setRoutingParameter(Avoid::segmentPenalty, 10.0);
    router.setRoutingParameter(Avoid::idealNudgingDistance, 6.0);
    router.setRoutingOption(Avoid::performUnifyingNudgingPreprocessingStep, true);
    router.setRoutingOption(Avoid::nudgeSharedPathsWithCommonEndPoint, false);
    std::map<NodeId, Avoid::ShapeRef *> shapes;
    std::map<NodeId, QRectF>            rectangles;
    for (const auto &node : nodes)
    {
        const auto &bounds = node.rectangle;
        if (!std::isfinite(bounds.left()) || !std::isfinite(bounds.top()) || !std::isfinite(bounds.right())
            || !std::isfinite(bounds.bottom()) || bounds.isEmpty() || shapes.contains(node.id))
            continue;
        rectangles.emplace(node.id, bounds);
        Avoid::Rectangle rectangle(Avoid::Point(bounds.left(), bounds.top()),
                                   Avoid::Point(bounds.right(), bounds.bottom()));
        auto *shape  = new Avoid::ShapeRef(&router, rectangle);
        auto *input  = new Avoid::ShapeConnectionPin(shape, 1, 0.5, 0, true, 0, Avoid::ConnDirUp);
        auto *output = new Avoid::ShapeConnectionPin(shape, 2, 0.5, 1, true, 0, Avoid::ConnDirDown);
        input->setExclusive(false);
        output->setExclusive(false);
        shapes.emplace(node.id, shape);
    }
    std::map<DependencyEdge, std::vector<PortRelation>> groups;
    std::vector<RoutedWire>                             failed;
    for (const auto &relation : relations)
    {
        if (!shapes.contains(relation.source.node) || !shapes.contains(relation.target.node))
        {
            const DependencyEdge edge{relation.source.node, relation.target.node};
            const auto found = std::find_if(failed.begin(), failed.end(),
                                            [&](const auto &wire)
                                            { return wire.source == edge.first && wire.target == edge.second; });
            if (found == failed.end())
                // The line keeps its logical edge and a reason, but no substitute route is drawn.
                failed.push_back({edge.first, edge.second, {relation}, {}, false, "连线端点缺少可用节点几何"});
            else
                found->ports.push_back(relation);
            continue;
        }
        groups[{relation.source.node, relation.target.node}].push_back(relation);
    }
    for (auto &wire : failed)
        wire.controlOnly = isControlOnlyEdge(wire.ports);
    std::vector<std::pair<RoutedWire, Avoid::ConnRef *>> connections;
    for (const auto &[edge, ports] : groups)
    {
        auto *connection = new Avoid::ConnRef(&router, Avoid::ConnEnd(shapes.at(edge.first), 2),
                                              Avoid::ConnEnd(shapes.at(edge.second), 1));
        connections.push_back({{edge.first, edge.second, ports, {}, isControlOnlyEdge(ports), {}}, connection});
    }
    router.processTransaction();
    std::vector<RoutedWire> routes;
    for (auto &[wire, connection] : connections)
    {
        const auto &path = connection->displayRoute().ps;
        if (!validOrthogonalRoute(connection->displayRoute(), rectangles))
        {
            // Reject missing routes and libavoid's straight-line fallback through obstacles.
            wire.error = "无法计算避障路径";
        }
        else
        {
            for (const auto &point : path)
                wire.points.emplace_back(point.x, point.y);
        }
        routes.push_back(std::move(wire));
    }
    routes.insert(routes.end(), std::make_move_iterator(failed.begin()), std::make_move_iterator(failed.end()));
    std::sort(routes.begin(), routes.end(), [](const auto &left, const auto &right)
    { return std::tie(left.source, left.target) < std::tie(right.source, right.target); });
    impl_->nodes.assign(nodes.begin(), nodes.end());
    impl_->relations.assign(relations.begin(), relations.end());
    impl_->routes = std::move(routes);
    return impl_->routes;
}

}
