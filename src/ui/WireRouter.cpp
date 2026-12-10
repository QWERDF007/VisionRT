#include "ui/WireRouter.h"

#include <libavoid/libavoid.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <tuple>

namespace visionrt {

namespace {
constexpr double kShapeBuffer      = 8.0;
constexpr double kMaxPreferredStub = 20.0;
constexpr double kEps              = 1e-6;

bool segmentIntersectsRect(const QPointF &start, const QPointF &finish, const QRectF &rectangle, double margin)
{
    const auto bounds = rectangle.adjusted(-margin + 0.001, -margin + 0.001, margin - 0.001, margin - 0.001);
    if (bounds.isEmpty())
        return false;
    if (std::abs(start.x() - finish.x()) <= kEps && start.x() > bounds.left() && start.x() < bounds.right())
        return std::min(start.y(), finish.y()) < bounds.bottom() && std::max(start.y(), finish.y()) > bounds.top();
    if (std::abs(start.y() - finish.y()) <= kEps && start.y() > bounds.top() && start.y() < bounds.bottom())
        return std::min(start.x(), finish.x()) < bounds.right() && std::max(start.x(), finish.x()) > bounds.left();
    return false;
}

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
        const bool vertical   = std::abs(start.x() - finish.x()) <= kEps;
        const bool horizontal = std::abs(start.y() - finish.y()) <= kEps;
        if (!vertical && !horizontal)
            return false;
        for (const auto &[id, rectangle] : rectangles)
        {
            (void)id;
            if (segmentIntersectsRect(start, finish, rectangle, 0.0))
                return false;
        }
    }
    return true;
}

bool isBendClear(const QPointF &p0, const QPointF &p1, const QPointF &p2, const QPointF &p3,
                 const std::map<NodeId, QRectF> &rectangles)
{
    for (const auto &[id, rect] : rectangles)
    {
        (void)id;
        if (segmentIntersectsRect(p0, p1, rect, 0.0)
            || segmentIntersectsRect(p1, p2, rect, kShapeBuffer)
            || segmentIntersectsRect(p2, p3, rect, 0.0))
            return false;
    }
    return true;
}

bool isDownwardHorizontalBend(const RoutedWire &wire)
{
    if (!wire.error.empty() || wire.points.size() < 4)
        return false;
    const auto &p0 = wire.points[0];
    const auto &p1 = wire.points[1];
    const auto &p2 = wire.points[2];
    const auto &p3 = wire.points[3];
    return std::abs(p0.x() - p1.x()) <= kEps && p1.y() > p0.y() + kEps
        && std::abs(p1.y() - p2.y()) <= kEps && std::abs(p2.x() - p1.x()) > kEps
        && std::abs(p2.x() - p3.x()) <= kEps;
}

bool hasIncomingHorizontalBend(const RoutedWire &wire)
{
    if (!wire.error.empty() || wire.points.size() < 6)
        return false;
    const auto  n  = wire.points.size();
    const auto &p0 = wire.points[n - 4];
    const auto &p1 = wire.points[n - 3];
    const auto &p2 = wire.points[n - 2];
    const auto &p3 = wire.points[n - 1];
    return std::abs(p0.x() - p1.x()) <= kEps && std::abs(p1.y() - p0.y()) > kEps
        && std::abs(p1.y() - p2.y()) <= kEps && std::abs(p2.x() - p1.x()) > kEps
        && std::abs(p2.x() - p3.x()) <= kEps && p3.y() > p2.y() + kEps;
}

void alignOutgoingRowBends(std::vector<RoutedWire> &routes, const std::map<NodeId, QRectF> &rectangles)
{
    std::map<NodeId, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < routes.size(); ++i)
    {
        if (isDownwardHorizontalBend(routes[i]))
            groups[routes[i].source].push_back(i);
    }
    for (const auto &[sourceId, indices] : groups)
    {
        const auto srcIt = rectangles.find(sourceId);
        if (srcIt == rectangles.end())
            continue;
        const double sourceBottom = srcIt->second.bottom();
        double       nextRowTop   = std::numeric_limits<double>::infinity();
        for (const auto &[id, rect] : rectangles)
        {
            (void)id;
            if (rect.top() > sourceBottom + kEps)
                nextRowTop = std::min(nextRowTop, rect.top());
        }
        if (!std::isfinite(nextRowTop) || nextRowTop - sourceBottom < 2.0 * kShapeBuffer)
            continue;
        const double idealY = sourceBottom + std::min((nextRowTop - sourceBottom) * 0.5, kMaxPreferredStub);

        bool canAlign = true;
        for (const auto idx : indices)
        {
            const auto &pts = routes[idx].points;
            if (idealY < pts[0].y() + kShapeBuffer - kEps)
            {
                canAlign = false;
                break;
            }
            const bool thirdDown = pts[3].y() > pts[2].y() + kEps;
            if (thirdDown ? (idealY > pts[3].y() - kShapeBuffer + kEps)
                          : (idealY < pts[3].y() + kShapeBuffer - kEps))
            {
                canAlign = false;
                break;
            }
            const QPointF p1(pts[1].x(), idealY);
            const QPointF p2(pts[2].x(), idealY);
            if (!isBendClear(pts[0], p1, p2, pts[3], rectangles))
            {
                canAlign = false;
                break;
            }
        }
        if (!canAlign)
            continue;
        for (const auto idx : indices)
        {
            routes[idx].points[1].setY(idealY);
            routes[idx].points[2].setY(idealY);
        }
    }
}

void alignIncomingRowBends(std::vector<RoutedWire> &routes, const std::map<NodeId, QRectF> &rectangles)
{
    std::map<NodeId, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < routes.size(); ++i)
    {
        if (hasIncomingHorizontalBend(routes[i]))
            groups[routes[i].target].push_back(i);
    }
    for (const auto &[targetId, indices] : groups)
    {
        const auto tgtIt = rectangles.find(targetId);
        if (tgtIt == rectangles.end())
            continue;
        const double targetTop     = tgtIt->second.top();
        double       prevRowBottom = -std::numeric_limits<double>::infinity();
        for (const auto &[id, rect] : rectangles)
        {
            (void)id;
            if (rect.bottom() < targetTop - kEps)
                prevRowBottom = std::max(prevRowBottom, rect.bottom());
        }
        if (!std::isfinite(prevRowBottom) || targetTop - prevRowBottom < 2.0 * kShapeBuffer)
            continue;
        const double idealY = targetTop - std::min((targetTop - prevRowBottom) * 0.5, kMaxPreferredStub);

        bool canAlign = true;
        for (const auto idx : indices)
        {
            const auto &pts = routes[idx].points;
            const auto  n   = pts.size();
            if (idealY > pts[n - 1].y() - kShapeBuffer + kEps)
            {
                canAlign = false;
                break;
            }
            const bool prevDown = pts[n - 4].y() < pts[n - 3].y() - kEps;
            if (prevDown ? (idealY < pts[n - 4].y() + kShapeBuffer - kEps)
                         : (idealY > pts[n - 4].y() - kShapeBuffer + kEps))
            {
                canAlign = false;
                break;
            }
            const QPointF p1(pts[n - 3].x(), idealY);
            const QPointF p2(pts[n - 2].x(), idealY);
            if (!isBendClear(pts[n - 4], p1, p2, pts[n - 1], rectangles))
            {
                canAlign = false;
                break;
            }
        }
        if (!canAlign)
            continue;
        for (const auto idx : indices)
        {
            const auto n = routes[idx].points.size();
            routes[idx].points[n - 3].setY(idealY);
            routes[idx].points[n - 2].setY(idealY);
        }
    }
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
    router.setRoutingParameter(Avoid::idealNudgingDistance, 0.0);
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
    alignOutgoingRowBends(routes, rectangles);
    alignIncomingRowBends(routes, rectangles);
    std::sort(routes.begin(), routes.end(), [](const auto &left, const auto &right)
    { return std::tie(left.source, left.target) < std::tie(right.source, right.target); });
    impl_->nodes.assign(nodes.begin(), nodes.end());
    impl_->relations.assign(relations.begin(), relations.end());
    impl_->routes = std::move(routes);
    return impl_->routes;
}

}
