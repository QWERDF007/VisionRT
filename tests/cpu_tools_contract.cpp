#include "ImageFixtures.h"
#include "ToolResultAssertions.h"
#include "core/Error.h"
#include "core/ProjectEditor.h"
#include "core/ProjectStorage.h"
#include "core/ToolRegistry.h"
#include "plugins/PluginLoader.h"

#include <core/ToolPackage.h>
#include <opencv2/imgcodecs.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cassert>
#include <iostream>
#include <limits>

using namespace visionrt;

namespace {
ToolResult execute(ToolRegistry &registry, const char *id, Values inputs)
{
    const auto *definition = registry.find(id);
    assert((definition));
    // 声明的每个端口都有编号：缺省值按编号补齐，名字从不参与查找。
    for (const auto &port : definition->inputs) inputs.try_emplace(port.id, port.defaultValue);
    Values parameters;
    for (const auto &port : definition->initParams) parameters.emplace(port.id, port.defaultValue);
    auto tool = registry.create(id);
    assert((tool->initialize(parameters)));
    auto result = tool->execute(inputs);
    assert((tool->release()));
    return result;
}

void success(const ToolResult &result)
{
    if (!testview::status(result))
        std::cerr << testview::status(result).message << '\n';
    assert((testview::status(result)));
}

void failure(const ToolResult &result)
{
    assert((!testview::status(result)));
    assert((!testview::status(result).message.empty()));
    // The two status keys are the tool's own answer and are never Missing.
    for (const auto &[id, value] : result.outputs)
        if (id != kStatusCodePort && id != kStatusMessagePort)
            assert(isMissing(value));
}

void geometryCreators(ToolRegistry &registry)
{
    const std::vector<std::pair<std::string, EncodedRegion>> cases{
        {"CreatePoint", makePoint(std::vector<cv::Point2d>{{1.25, 2.5}, {7, 9}})},
        {"CreateLine", makeSegment({1.25, 2.5}, {7, 9})},
        {"CreateRotatedRectangle", makeRectangle(1.25, 2.5, 37.5, 19.25, 23.75)},
        {"CreateCircle", makeCircle({12.25, 23.5}, 37.75)},
        {"CreatePolygon", makePolygon(std::vector<cv::Point2d>{{1.25, 2.5}, {7, 9}, {2, 15}})}
    };
    ProjectEditor editor;
    for (const auto &[id, region] : cases)
    {
        const auto node = editor.addNode("flow_1", *registry.find(id), {0, 0});
        editor.setLiteral("flow_1", node, 1, shapeValue(std::ranges::find(registry.find(id)->inputs, PortId{1}, &PortDefinition::id)->type.type, ROI{{region}}));
    }
    auto          project = editor.project();
    QTemporaryDir directory;
    assert(directory.isValid());
    const auto     path = std::filesystem::path(directory.filePath("geometry.vrtapp").toStdWString());
    ProjectStorage storage(registry);
    storage.save(project, path);
    const auto loaded = storage.load(path);
    assert(loaded.toolUpdates.empty());
    for (std::size_t i = 0; i < cases.size(); ++i)
    {
        const auto &node   = loaded.project.flows.front().nodes[i];
        const auto  result = execute(registry, node.toolId.c_str(),
                                     {
                                        {1, node.inputs.at(1).literal}
        });
        success(result);
        assert(*shapeRegions(result.outputs.at(2)) == ROI({{cases[i].second}}));
    }
}

void saveImage(const QString &path, unsigned char value)
{
    std::vector<unsigned char> bytes;
    assert((cv::imencode(".png", cv::Mat(2, 3, CV_8UC1, cv::Scalar(value)), bytes)));
    QFile file(path);
    assert((file.open(QIODevice::WriteOnly)));
    assert(
        (file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size()) == static_cast<qint64>(bytes.size())));
}

void readImages(ToolRegistry &registry)
{
    QTemporaryDir directory;
    assert((directory.isValid()));
    const auto folder = directory.path() + QString::fromUtf8("/中文目录");
    assert((QDir().mkpath(folder)));
    saveImage(folder + "/b.png", 22);
    saveImage(folder + "/a.png", 11);
    // A path literal is read relative to the product directory, so the fixture hands the tool the
    // absolute location it actually created.
    const auto qtext = [&](const char *name)
    {
        return (directory.path() + QLatin1Char('/') + QString::fromUtf8(name)).toUtf8().toStdString();
    };
    Values inputs{
        {1,                qtext("中文目录")},
        {2,                                false},
        {3,                std::string("循环")},
        {4, std::string("顺序（下一张）")},
        {5,                      std::int32_t(2)},
        {6,                                false}
    };
    auto result = execute(registry, "ReadImage", inputs);
    success(result);
    const auto &images = std::get<DataRef<Image>>(result.outputs.at(2));
    assert((images.get().size() == 2));
    assert((images.get()[0].at<unsigned char>(0, 0) == 11));
    assert((images.get()[1].at<unsigned char>(0, 0) == 22));
    const auto paths = nestedOf<NestedVector<std::string, 1>>(std::get<Array>(result.outputs.at(3)));
    assert((paths[0].ends_with("/a.png") && paths[1].ends_with("/b.png")));
    inputs[5] = std::int32_t{-1};
    result    = execute(registry, "ReadImage", inputs);
    failure(result);
    inputs[5] = std::int32_t{1};
    result    = execute(registry, "ReadImage", inputs);
    success(result);
    assert((std::get<DataRef<Image>>(result.outputs.at(2)).get().size() == 1));
    saveImage(folder + "/a.png", 99);
    inputs[6] = true;
    result    = execute(registry, "ReadImage", inputs);
    success(result);
    assert((std::get<DataRef<Image>>(result.outputs.at(2)).get()[0].at<unsigned char>(0, 0) == 99));
    inputs[6] = false;
    QFile corrupt(folder + "/c.png");
    assert((corrupt.open(QIODevice::WriteOnly)));
    assert((corrupt.write("corrupt") == 7));
    corrupt.close();
    inputs[1] = qtext("中文目录/c.png");
    result    = execute(registry, "ReadImage", inputs);
    failure(result);
    assert((testview::status(result).message.find("c.png") != std::string::npos));
    const auto  oversized = testing::oversizedBmp();
    std::string decoderDetail;
    try
    {
        cv::imdecode(oversized, cv::IMREAD_COLOR);
    }
    catch (const cv::Exception &error)
    {
        decoderDetail = error.what();
    }
    assert((decoderDetail.find("validateInputImageSize") != std::string::npos));
    QFile oversizedFile(folder + "/oversized.bmp");
    assert((oversizedFile.open(QIODevice::WriteOnly)));
    assert(oversizedFile.write(reinterpret_cast<const char *>(oversized.data()), oversized.size())
           == static_cast<qint64>(oversized.size()));
    oversizedFile.close();
    result = execute(registry, "ReadImage",
                     {
                         {1,  qtext("中文目录/oversized.bmp")},
                         {2,                                false},
                         {3,                std::string("循环")},
                         {4, std::string("顺序（下一张）")},
                         {5,                      std::int32_t(1)},
                         {6,                                false}
    });
    failure(result);
    // The readable reason is the message; the decoder text is a detail the diagnostic keeps apart.
    const auto decodeStatus = testview::status(result);
    assert((decodeStatus.code == 101004));
    assert((decodeStatus.message.find("图像解码失败") != std::string::npos));
    assert((decodeStatus.message.find("oversized.bmp") != std::string::npos));
    assert((decodeStatus.message.find("批次索引 0") != std::string::npos));
    assert((decodeStatus.message.find("OpenCV") == std::string::npos));
    assert((decodeStatus.detail == decoderDetail));
    inputs[1] = qtext("中文目录/a.png");
    success(execute(registry, "ReadImage", inputs));
    inputs[1] = qtext("absent.png");
    failure(execute(registry, "ReadImage", inputs));
    assert((QDir().mkpath(directory.path() + "/empty")));
    result = execute(registry, "ReadImage",
                     {
                         {1,                       qtext("empty")},
                         {2,                                false},
                         {3,                std::string("循环")},
                         {4, std::string("顺序（下一张）")},
                         {5,                      std::int32_t(1)},
                         {6,                                false}
    });
    // 空目录没有任何可用文件，按规范明确失败而不是发布空批次。
    failure(result);
    assert((testview::status(result).message.find("没有可用图像") != std::string::npos));
    const auto unicodeFolder = directory.path() + "/unicode_sort";
    assert((QDir().mkpath(unicodeFolder)));
    const auto supplementaryName = QString::fromUtf8("\xF0\x90\x80\x80.png"); // U+10000
    const auto bmpName           = QString::fromUtf8("\xEE\x80\x80.png");     // U+E000
    saveImage(unicodeFolder + "/" + supplementaryName, 100);
    saveImage(unicodeFolder + "/" + bmpName, 14);
    const Values unicodeInputs{
        {1,                qtext("unicode_sort")},
        {2,                                false},
        {3,                std::string("循环")},
        {4, std::string("顺序（下一张）")},
        {5,                      std::int32_t(2)},
        {6,                                false}
    };
    result = execute(registry, "ReadImage", unicodeInputs);
    success(result);
    const auto &orderedImages = std::get<DataRef<Image>>(result.outputs.at(2));
    assert((orderedImages.get().size() == 2));
    assert((orderedImages.get()[0].at<unsigned char>(0, 0) == 14));
    assert((orderedImages.get()[1].at<unsigned char>(0, 0) == 100));
    const auto orderedPaths = nestedOf<NestedVector<std::string, 1>>(std::get<Array>(result.outputs.at(3)));
    assert((orderedPaths[0].ends_with(bmpName.toUtf8().toStdString())));
    assert((orderedPaths[1].ends_with(supplementaryName.toUtf8().toStdString())));
}

DataRef<Image> fixtureImages()
{
    cv::Mat bars(64, 96, CV_8UC1, cv::Scalar(0));
    bars.colRange(10, 30).setTo(255);
    bars.colRange(55, 75).setTo(255);
    return DataRef<Image>(Image{(cv::Mat(64, 96, CV_8UC1, cv::Scalar(0))), (std::move(bars))});
}

void projection(ToolRegistry &registry)
{
    const auto images = fixtureImages();
    auto       result = execute(registry, "ProjectRoi",
                                {
                              {1, images}
    });
    success(result);
    const auto &rois = std::get<visionrt::Rectangle>(result.outputs.at(2));
    assert((rois.get().size() == 2 && rois.get()[0].empty()));
    assert((rois.get()[1].size() == 2));
    const std::array<float, 6> first{2, 10, 0, 20, 64, 0};
    const std::array<float, 6> second{2, 55, 0, 20, 64, 0};
    assert((std::equal(first.begin(), first.end(), rois.get()[1][0].begin())));
    assert((std::equal(second.begin(), second.end(), rois.get()[1][1].begin())));
    assert(!result.outputs.contains(3));
    result = execute(registry, "ProjectRoi",
                     {
                         {1,           images},
                         {7, std::int32_t{25}},
                         {6, std::int32_t{60}},
                         {8, std::int32_t{12}}
    });
    success(result);
    const auto merged = std::get<visionrt::Rectangle>(result.outputs.at(2)).get()[1][0];
    assert((merged[1] == 0 && merged[3] == 87));
    result = execute(registry, "ProjectRoi",
                     {
                         {1,              images},
                         {2,    std::string("y")},
                         {3, std::string("dark")},
                         {4,     std::int32_t{0}}
    });
    success(result);
    assert((std::get<visionrt::Rectangle>(result.outputs.at(2)).get()[1].empty()));
    result = execute(registry, "ProjectRoi",
                     {
                         {1,            images},
                         {2,  std::string("y")},
                         {4, std::int32_t{255}},
                         {5,  std::int32_t{40}}
    });
    success(result);
    const auto vertical = std::get<visionrt::Rectangle>(result.outputs.at(2)).get()[1][0];
    assert((vertical[1] == 0 && vertical[2] == 0 && vertical[3] == 96 && vertical[4] == 64));
    result = execute(registry, "ProjectRoi",
                     {
                         {1,           images},
                         {5, std::int32_t{65}}
    });
    success(result);
    assert((std::get<visionrt::Rectangle>(result.outputs.at(2)).get()[1].empty()));
    failure(execute(registry, "ProjectRoi",
                    {
                        {1, Missing{}}
    }));
    failure(execute(registry, "ProjectRoi",
                    {
                        {1,            images},
                        {4, std::int32_t{256}}
    }));
}

void crop(ToolRegistry &registry)
{
    const auto &tool = *registry.find("CropImage");
    const auto outputImage = std::ranges::find(tool.outputs, PortId{2}, &PortDefinition::id);
    const auto outputRect = std::ranges::find(tool.outputs, PortId{3}, &PortDefinition::id);
    assert(outputImage != tool.outputs.end() && !outputImage->imageVisible);
    assert((outputRect != tool.outputs.end() && outputRect->type.type == Type::Rectangle
            && outputRect->image == PortRef{PortStage::Inputs, 1}));
    for (PortId id = 3; id <= 6; ++id)
    {
        const auto port = std::ranges::find(tool.inputs, id, &PortDefinition::id);
        assert(port != tool.inputs.end() && port->tab == ParameterTab::Detection && port->group == "偏移"
               && std::get<std::int32_t>(port->defaultValue) == 0);
    }
    const auto images = fixtureImages();
    auto       result = execute(registry, "CropImage",
                                {
                              {1,                                     images},
                              {2, Rectangle::fromEncoded(ROI{{{2, 10, 0, 20, 64, 0}}})}
    });
    success(result);
    const auto &crops = std::get<DataRef<Image>>(result.outputs.at(2));
    assert((crops.get().size() == images.get().size()));
    for (std::size_t index = 0; index < crops.get().size(); ++index)
    {
        const auto &image = crops.get()[index];
        assert((image.rows == 64 && image.cols == 20));
        assert((cv::countNonZero(image != (index == 0 ? 0 : 255)) == 0));
        cv::Mat downstream = image;
        downstream.setTo(73);
        assert(cv::countNonZero(images.get()[index](cv::Rect(10, 0, 20, 64)) != (index == 0 ? 0 : 255)) == 0);
        assert(image.isContinuous() && image.step[0] == image.cols * image.elemSize());
    }
    assert((!result.outputs.contains(99))); // 未声明的编号不会出现在结果里
    assert((std::get<Rectangle>(result.outputs.at(3)).get()
            == ROI{{makeRectangle(10, 0, 20, 64)}, {makeRectangle(10, 0, 20, 64)}}));
    const DataRef<Image> mixed(
        Image{(cv::Mat(8, 10, CV_8UC1, cv::Scalar(11))), (cv::Mat(5, 6, CV_8UC1, cv::Scalar(29)))});
    result = execute(registry, "CropImage",
                     {
                         {1, mixed}, {2, Rectangle::fromEncoded(ROI{{{2, 4, 3, 4, 4, 0}}})}, {7, false}
    });
    success(result);
    const auto &mixedCrops = std::get<DataRef<Image>>(result.outputs.at(2)).get();
    assert((mixedCrops.size() == 2 && mixedCrops[0].rows == 4 && mixedCrops[0].cols == 4));
    assert((mixedCrops[1].rows == 2 && mixedCrops[1].cols == 2));
    for (std::size_t index = 0; index < mixedCrops.size(); ++index)
    {
        assert((cv::countNonZero(mixedCrops[index] != (index == 0 ? 11 : 29)) == 0));
        assert((mixedCrops[index].u == mixed.get()[index].u));
        assert((mixedCrops[index].step == mixed.get()[index].step));
    }
    assert((std::get<Rectangle>(result.outputs.at(3)).get()
            == ROI{{makeRectangle(4, 3, 4, 4)}, {makeRectangle(4, 3, 2, 2)}}));
    failure(execute(registry, "CropImage",
                    {
                        {1,                                   mixed},
                        {2, Rectangle::fromEncoded(ROI{{{2, 7, 6, 2, 2, 0}}})}
    }));
    const DataRef<Image> solid(Image{(cv::Mat(5, 5, CV_8UC1, cv::Scalar(17)))});
    const auto           run = [&](PortValue rectangle)
    {
        return execute(registry, "CropImage",
                       {
                           {1,                solid},
                           {2, std::move(rectangle)}
        });
    };
    result = run(Rectangle::fromEncoded(ROI{{{2, 1, 1, 2, 2, 45}}}));
    success(result);
    const auto &rotated = std::get<DataRef<Image>>(result.outputs.at(2)).get()[0];
    assert((rotated.rows == 4 && rotated.cols == 4));
    assert((cv::countNonZero(rotated) == 4));
    assert((rotated.at<unsigned char>(1, 1) == 17 && rotated.at<unsigned char>(0, 0) == 0));
    result = run(Rectangle::fromEncoded(ROI{{{2, -1, -1, 3, 3, 0}}}));
    success(result);
    const auto &clipped = std::get<DataRef<Image>>(result.outputs.at(2)).get()[0];
    assert((clipped.rows == 2 && clipped.cols == 2));
    assert((cv::countNonZero(solid.get()[0] != 17) == 0));
    failure(run(Rectangle::fromEncoded(ROI{{{2, 6, 0, 2, 2, 0}}})));
    failure(run(Circle::fromEncoded(ROI{{{3, 2.5F, 2.5F, 1}}})));
    failure(run(Line::fromEncoded(ROI{{{1, 0, 0, 3, 3}}})));
    failure(run(Missing{}));
    failure(run(Rectangle::fromEncoded(ROI{
        {{2, 0, 0, 2, 2, 0}, {2, 2, 2, 2, 2, 0}}
    })));
    result = execute(registry, "CropImage",
                     {
                         {1,                 DataRef<Image>(Image{})},
                         {2, Rectangle::fromEncoded(ROI{{{2, 0, 0, 2, 2, 0}}})}
    });
    success(result);
    assert((std::get<DataRef<Image>>(result.outputs.at(2)).get().empty()));
    assert(std::get<Rectangle>(result.outputs.at(3)).get().empty());
}

void incompleteInstallation(ToolRegistry &completeRegistry)
{
    ToolRegistry registry;
    registry.addDefinition(*completeRegistry.find("AdaptiveThreshold"));
    registry.setNativeProvider(completeRegistry.nativeProvider());
    assert((registry.availability("ReadImage").state == ToolAvailability::DefinitionMissing));
    cv::Mat pixels(5, 5, CV_8UC1, cv::Scalar(50));
    pixels(cv::Rect(2, 0, 3, 5)).setTo(200);
    const auto result = execute(registry, "AdaptiveThreshold",
                                {
                                    {1, DataRef<Image>(Image{(std::move(pixels))})},
                                    {2,                            std::int32_t{3}},
                                    {3,                                        0.0}
    });
    success(result);
    const auto &output = std::get<DataRef<Image>>(result.outputs.at(2)).get()[0];
    assert((output.rows == 5 && output.cols == 5 && output.type() == CV_8UC1));
}
} // namespace

int main(int argc, char **argv)
{
    // A contract failure is a message, not a silent abort: a test that dies without one hides
    // which declaration or value broke.
    try
    {
        assert((argc == 2));
        ToolRegistry registry;
        registry.setNativeProvider(std::make_shared<PluginLoader>());
        registry.registerPackage(readToolsPackage(std::filesystem::u8path(argv[1])));
        registry.loadNativeImplementations();
        geometryCreators(registry);
        readImages(registry);
        projection(registry);
        crop(registry);
        incompleteInstallation(registry);
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
