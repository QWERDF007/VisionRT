#include "ui/WireRouter.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>

int main()
{
    using namespace visionrt;
    constexpr NodeId sourceId = 9'007'199'254'740'993ULL;
    WireRouter router;
    std::vector<NodeBounds> nodes{{sourceId, QRectF(0, 0, 156, 52)},
                                   {2, QRectF(0, 160, 156, 52)}, {3, QRectF(0, 320, 156, 52)}};
    // Port identity is the number: source 2 carries the image batch to both consumers, source 3
    // carries the path list to node 3's second input.
    std::vector<PortRelation> relations{{{sourceId, 2}, {2, 1}},
                                        {{sourceId, 2}, {3, 1}},
                                        {{sourceId, 3}, {3, 2}}};
    const auto verify = [&](const std::vector<RoutedWire> &routes)
    {
        for (const auto &wire : routes)
        {
            const auto source = std::ranges::find(nodes, wire.source, &NodeBounds::id);
            const auto target = std::ranges::find(nodes, wire.target, &NodeBounds::id);
            assert(source != nodes.end() && target != nodes.end());
            assert(wire.points.size() >= 2);
            const auto sourcePin = QPointF(source->rectangle.center().x(), source->rectangle.bottom());
            const auto targetPin = QPointF(target->rectangle.center().x(), target->rectangle.top());
            assert(wire.points.front() == sourcePin && wire.points.back() == targetPin);
            assert(wire.points[1].y() > sourcePin.y());
            assert(wire.points[wire.points.size() - 2].y() < targetPin.y());
            for (std::size_t index = 1; index < wire.points.size(); ++index)
            {
                const auto &start = wire.points[index - 1];
                const auto &finish = wire.points[index];
                assert(start.x() == finish.x() || start.y() == finish.y());
                for (const auto &node : nodes)
                {
                    const auto bounds = node.rectangle.adjusted(0.001, 0.001, -0.001, -0.001);
                    if (start.x() == finish.x() && start.x() > bounds.left() && start.x() < bounds.right())
                        assert(std::max(start.y(), finish.y()) <= bounds.top()
                               || std::min(start.y(), finish.y()) >= bounds.bottom());
                    if (start.y() == finish.y() && start.y() > bounds.top() && start.y() < bounds.bottom())
                        assert(std::max(start.x(), finish.x()) <= bounds.left()
                               || std::min(start.x(), finish.x()) >= bounds.right());
                }
            }
        }
    };
    auto routes = router.route(nodes, relations);
    assert(routes.size() == 2);
    assert(routes[1].source == sourceId && routes[1].target == 3 && routes[1].ports.size() == 2);
    assert(routes[1].ports[0] == relations[1] && routes[1].ports[1] == relations[2]);
    assert(routes[1].points.size() >= 4);
    verify(routes);
    const auto blockedPath = routes[1].points;
    nodes[1].rectangle.translate(300, 0);
    routes = router.route(nodes, relations);
    verify(routes);
    assert(routes[1].points != blockedPath);
    nodes[2].rectangle = QRectF(-250, -160, 240, 76);
    routes = router.route(nodes, relations);
    verify(routes);
    nodes.erase(nodes.begin() + 1);
    relations.erase(relations.begin());
    routes = router.route(nodes, relations);
    assert(routes.size() == 1 && routes.front().ports.size() == 2);
    verify(routes);
    assert(router.route(nodes, {}).empty());
    routes = router.route(nodes, relations);
    verify(routes);
    relations.push_back({{sourceId, 2}, {999, 1}});
    routes = router.route(nodes, relations);
    assert(routes.size() == 2);
    const auto broken = std::find_if(routes.begin(), routes.end(), [](const auto &wire) { return wire.target == 999; });
    const auto valid  = std::find_if(routes.begin(), routes.end(), [](const auto &wire) { return wire.target == 3; });
    assert(broken != routes.end() && !broken->error.empty());
    assert(valid != routes.end() && valid->error.empty() && valid->points.size() >= 2);
    const auto brokenRelations = relations;
    relations.pop_back();
    routes = router.route(nodes, relations);
    assert(routes.size() == 1 && routes.front().error.empty() && routes.front().target == 3);
    verify(routes);
    relations = brokenRelations;
    routes    = router.route(nodes, relations);
    assert(routes.size() == 2);
    nodes[0].rectangle.setX(std::numeric_limits<double>::quiet_NaN());
    routes = router.route(nodes, relations);
    assert(std::any_of(routes.begin(), routes.end(), [](const auto &wire) { return !wire.error.empty(); }));

    // Real 160x64 node dimensions with 40px vertical/horizontal gaps (cellWidth=200, cellHeight=104).
    const std::vector<NodeBounds> gridNodes{{1, QRectF(0, 0, 160, 64)},
                                            {2, QRectF(0, 104, 160, 64)},
                                            {3, QRectF(0, 208, 160, 64)}};
    const std::vector<PortRelation> gridRelations{{{1, 2}, {2, 1}}, {{1, 2}, {3, 1}}, {{2, 2}, {3, 2}}};
    routes = router.route(gridNodes, gridRelations);
    assert(routes.size() == 3);
    assert(routes[0].error.empty() && routes[1].error.empty() && routes[2].error.empty());
    assert(routes[1].points.size() >= 4);

    // Diagonal column offset with 40px gap must stay orthogonal without crossing node 2.
    const std::vector<NodeBounds> offsetNodes{{1, QRectF(200, 0, 160, 64)},
                                              {2, QRectF(0, 104, 160, 64)},
                                              {3, QRectF(0, 208, 160, 64)}};
    routes = router.route(offsetNodes, gridRelations);
    assert(routes.size() == 3);
    assert(routes[0].error.empty() && routes[1].error.empty() && routes[2].error.empty());
    for (std::size_t index = 1; index < routes[1].points.size(); ++index)
        assert(routes[1].points[index - 1].x() == routes[1].points[index].x()
               || routes[1].points[index - 1].y() == routes[1].points[index].y());

    // Sealed input pin (gap <= 2 * shapeBufferDistance) must fail visibly instead of returning a
    // diagonal or vertical fallback straight line through an obstacle.
    const std::vector<NodeBounds> sealedNodes{{1, QRectF(200, 0, 160, 64)},
                                              {2, QRectF(0, 80, 160, 64)},
                                              {3, QRectF(0, 160, 160, 64)}};
    routes = router.route(sealedNodes, gridRelations);
    assert(routes.size() == 3);
    assert(routes[1].source == 1 && routes[1].target == 3);
    assert(routes[1].points.empty() && routes[1].error == "无法计算避障路径");

    const std::vector<NodeBounds> verticalSealedNodes{{1, QRectF(0, 0, 160, 64)},
                                                      {2, QRectF(0, 80, 160, 64)},
                                                      {3, QRectF(0, 160, 160, 64)}};
    routes = router.route(verticalSealedNodes, gridRelations);
    assert(routes.size() == 3);
    assert(routes[1].source == 1 && routes[1].target == 3);
    assert(routes[1].points.empty() && routes[1].error == "无法计算避障路径");

    // controlOnly is true iff every relation on the edge targets Inputs reserved port 0 (kUpstreamStatusPort).
    const std::vector<NodeBounds> controlNodes{{1, QRectF(0, 0, 160, 64)},
                                               {2, QRectF(0, 104, 160, 64)},
                                               {3, QRectF(200, 104, 160, 64)}};
    const std::vector<PortRelation> controlRelations{
        {{1, 2}, {2, kUpstreamStatusPort, PortStage::Inputs}},
        {{1, 2}, {3, kUpstreamStatusPort, PortStage::Inputs}},
        {{1, 2}, {3, 1, PortStage::Inputs}}
    };
    routes = router.route(controlNodes, controlRelations);
    assert(routes.size() == 2);
    assert(routes[0].target == 2 && routes[0].controlOnly);
    assert(routes[1].target == 3 && !routes[1].controlOnly);

    // 1-to-4 diamond fan-out topology must route orthogonally without crossing any node rectangle.
    const std::vector<NodeBounds> fanoutNodes{
        {1, QRectF(400, 0, 160, 64)},
        {2, QRectF(0, 104, 160, 64)},
        {3, QRectF(200, 104, 160, 64)},
        {4, QRectF(600, 104, 160, 64)},
        {5, QRectF(800, 104, 160, 64)},
        {6, QRectF(400, 208, 160, 64)}
    };
    const std::vector<PortRelation> fanoutRelations{
        {{1, 2}, {2, 1}}, {{1, 2}, {3, 1}}, {{1, 2}, {4, 1}}, {{1, 2}, {5, 1}},
        {{2, 2}, {6, 1}}, {{3, 2}, {6, 2}}, {{4, 2}, {6, 3}}, {{5, 2}, {6, 4}}
    };
    routes = router.route(fanoutNodes, fanoutRelations);
    assert(routes.size() == 8);
    for (const auto &wire : routes)
    {
        assert(wire.error.empty() && !wire.controlOnly);
        assert(wire.points.size() >= 2);
        const auto source = std::ranges::find(fanoutNodes, wire.source, &NodeBounds::id);
        const auto target = std::ranges::find(fanoutNodes, wire.target, &NodeBounds::id);
        assert(source != fanoutNodes.end() && target != fanoutNodes.end());
        assert(wire.points.front() == QPointF(source->rectangle.center().x(), source->rectangle.bottom()));
        assert(wire.points.back() == QPointF(target->rectangle.center().x(), target->rectangle.top()));
        for (std::size_t index = 1; index < wire.points.size(); ++index)
        {
            const auto &start  = wire.points[index - 1];
            const auto &finish = wire.points[index];
            assert(start.x() == finish.x() || start.y() == finish.y());
            for (const auto &node : fanoutNodes)
            {
                const auto bounds = node.rectangle.adjusted(0.001, 0.001, -0.001, -0.001);
                if (start.x() == finish.x() && start.x() > bounds.left() && start.x() < bounds.right())
                    assert(std::max(start.y(), finish.y()) <= bounds.top()
                           || std::min(start.y(), finish.y()) >= bounds.bottom());
                if (start.y() == finish.y() && start.y() > bounds.top() && start.y() < bounds.bottom())
                    assert(std::max(start.x(), finish.x()) <= bounds.left()
                           || std::min(start.x(), finish.x()) >= bounds.right());
            }
        }
    }

    // Bend height alignment: moving a branch node beside node 1 (col 1, row 1) with an empty
    // cell directly below node 1 must bend at the exact same y = 84 as when placed below node 1.
    const std::vector<NodeBounds> belowBranchNodes{
        {1, QRectF(0, 0, 160, 64)},
        {5, QRectF(0, 104, 160, 64)},
        {2, QRectF(0, 208, 160, 64)},
        {3, QRectF(0, 312, 160, 64)}
    };
    const std::vector<PortRelation> branchRelations{
        {{1, 2}, {2, 1}}, {{1, 2}, {3, 1}}, {{2, 2}, {3, 2}}, {{1, 2}, {5, 1}}
    };
    const auto belowBranchRoutes = router.route(belowBranchNodes, branchRelations);
    const auto wire13Below = std::find_if(belowBranchRoutes.begin(), belowBranchRoutes.end(),
                                          [](const auto &w) { return w.source == 1 && w.target == 3; });
    assert(wire13Below != belowBranchRoutes.end() && wire13Below->points.size() >= 4);
    assert(std::abs(wire13Below->points[1].y() - 84.0) <= 1e-6);

    const std::vector<NodeBounds> sideBranchNodes{
        {1, QRectF(0, 0, 160, 64)},
        {5, QRectF(200, 104, 160, 64)},
        {2, QRectF(0, 208, 160, 64)},
        {3, QRectF(0, 312, 160, 64)}
    };
    const auto sideBranchRoutes = router.route(sideBranchNodes, branchRelations);
    const auto wire13Side = std::find_if(sideBranchRoutes.begin(), sideBranchRoutes.end(),
                                         [](const auto &w) { return w.source == 1 && w.target == 3; });
    const auto wire15Side = std::find_if(sideBranchRoutes.begin(), sideBranchRoutes.end(),
                                         [](const auto &w) { return w.source == 1 && w.target == 5; });
    assert(wire13Side != sideBranchRoutes.end() && wire13Side->points.size() >= 4);
    assert(wire15Side != sideBranchRoutes.end() && wire15Side->points.size() >= 4);
    assert(std::abs(wire13Side->points[1].y() - 84.0) <= 1e-6);
    assert(std::abs(wire15Side->points[1].y() - 84.0) <= 1e-6);

    // Different sources crossing horizontally in the same row gap must merge onto row-gap centerline y = 84.
    const std::vector<NodeBounds> crossNodes{
        {1, QRectF(0, 0, 160, 64)},
        {2, QRectF(200, 0, 160, 64)},
        {3, QRectF(0, 104, 160, 64)},
        {4, QRectF(400, 104, 160, 64)}
    };
    const std::vector<PortRelation> crossRelations{{{1, 2}, {4, 1}}, {{2, 2}, {3, 1}}};
    const auto crossRoutes = router.route(crossNodes, crossRelations);
    assert(crossRoutes.size() == 2);
    assert(crossRoutes[0].points.size() >= 4 && crossRoutes[1].points.size() >= 4);
    assert(std::abs(crossRoutes[0].points[1].y() - 84.0) <= 1e-6);
    assert(std::abs(crossRoutes[1].points[1].y() - 84.0) <= 1e-6);

    // Stacked vertical layout (1 -> 2 -> 5 -> 3 -> 4): incoming horizontal return (1 -> 5)
    // and outgoing horizontal departure (2 -> 3) in the same row gap must merge onto y = 188.
    const std::vector<NodeBounds> stackedNodes{
        {1, QRectF(0, 0, 160, 64)},
        {2, QRectF(0, 104, 160, 64)},
        {5, QRectF(0, 208, 160, 64)},
        {3, QRectF(0, 312, 160, 64)},
        {4, QRectF(0, 416, 160, 64)}
    };
    const std::vector<PortRelation> stackedRelations{
        {{1, 2}, {2, 1}}, {{1, 2}, {5, 1}}, {{2, 2}, {3, 1}}, {{1, 2}, {3, 2}}, {{3, 2}, {4, 1}}
    };
    const auto stackedRoutes = router.route(stackedNodes, stackedRelations);
    const auto wire15Stacked = std::find_if(stackedRoutes.begin(), stackedRoutes.end(),
                                            [](const auto &w) { return w.source == 1 && w.target == 5; });
    const auto wire23Stacked = std::find_if(stackedRoutes.begin(), stackedRoutes.end(),
                                            [](const auto &w) { return w.source == 2 && w.target == 3; });
    assert(wire15Stacked != stackedRoutes.end() && wire15Stacked->points.size() >= 6);
    assert(wire23Stacked != stackedRoutes.end() && wire23Stacked->points.size() >= 4);
    assert(std::abs(wire15Stacked->points[wire15Stacked->points.size() - 3].y() - 188.0) <= 1e-6);
    assert(std::abs(wire23Stacked->points[1].y() - 188.0) <= 1e-6);

    std::cout << "[Wire Router Contract Passed] Per-line errors preserve valid routes; geometry failures stay diagnosable.\n";
}
