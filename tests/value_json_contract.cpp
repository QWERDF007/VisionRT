#include "core/ValueJson.h"
#include "ToolResultAssertions.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>

using namespace visionrt;

namespace {
template<class Action>
void rejects(Action action)
{
    bool rejected = false;
    try { action(); }
    catch (const ContractError &) { rejected = true; }
    assert(rejected);
}

void roundtrip(const PortValue &value, const TypeSpec &type)
{
    assert(ValueJson::decodeType(ValueJson::encodeType(type)) == type);
    assert(equalValues(value, ValueJson::parse(ValueJson::text(value, type), type)));
}
}

int main()
{
    roundtrip(Direction::fromNested({{{10, 20, 5, 90}}, {}, {{2, 3, 4, 0}}}), {Type::Direction});
    roundtrip(CoordinateFrame2D::fromNested({{{3, 4, 2, 1, -1, 3}}}), {Type::CoordinateFrame2D});
    const TypeSpec type{Type::Array, DType::Int, 2};
    const auto     value = ValueJson::parse("[[2147483647], [], [-2147483648]]", type);
    const auto    &items = nestedOf<NestedVector<std::int32_t, 2>>(std::get<Array>(value));
    assert(items.size() == 3 && items[0][0] == 2147483647 && items[1].empty());
    assert(items[2][0] == std::numeric_limits<std::int32_t>::min());
    assert(equalValues(value, ValueJson::parse(ValueJson::text(value, type), type)));
    assert(ValueJson::encode(value, type).toArray()[1].toArray().isEmpty());
    assert(ValueJson::encodeType(type) == QJsonValue(QStringLiteral("int[][]")));
    assert(ValueJson::decodeType(ValueJson::encodeType(type)) == type);
    const std::map<DType, QString> leaves{
        {   DType::Int,            "[-2147483648,2147483647]"},
        {DType::Double,                 "[16777217.125,-2.5]"},
        {  DType::Bool,                        "[true,false]"},
        {DType::String, R"(["中文","\"\\\n", "null", ""])"}
    };
    std::size_t checked = 0;
    for (const auto &arrayType : Array::supportedTypes())
    {
        auto source = leaves.at(*arrayType.dtype);
        for (int rank = 1; rank < arrayType.rank; ++rank) source = '[' + source + ", []]";
        const auto decoded = ValueJson::parse(source, arrayType);
        assert(ValueJson::encode(decoded, arrayType).toArray() == QJsonDocument::fromJson(source.toUtf8()).array());
        roundtrip(decoded, arrayType);
        roundtrip(Array::empty(*arrayType.dtype, arrayType.rank), arrayType);
        if (arrayType.rank > 1)
            rejects([&] { ValueJson::parse(leaves.at(*arrayType.dtype), arrayType); });
        ++checked;
    }
    assert(checked == 16);
    const ValueJson::Document document(R"json({"nodes":[{
        "integer":-2147483649,"valid":-2147483648,
        "real":-2147483649,"array":[[],[-2147483649]],
        "text":"quoted \"123\" and -2147483649"}]})json");
    rejects([&] { document.decode({"nodes", "0", "integer"}, {Type::Int}); });
    rejects([&] { document.decode({"nodes", "0", "array"}, type); });
    assert(std::get<std::int32_t>(document.decode({"nodes", "0", "valid"}, {Type::Int}))
           == std::numeric_limits<std::int32_t>::min());
    assert(std::isfinite(std::get<double>(document.decode({"nodes", "0", "real"}, {Type::Double}))));
    assert(std::get<std::string>(document.decode({"nodes", "0", "text"}, {Type::String}))
               .ends_with("-2147483649"));
    rejects([&] { document.decode({"nodes", "2", "valid"}, {Type::Int}); });
    rejects([] { ValueJson::Document(R"({"broken":[1,]})"); });
    for (const auto number : {std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max(),
                              std::int32_t{0}, std::int32_t{123456}})
    {
        roundtrip(number, {Type::Int});
        assert(ValueJson::text(number, {Type::Int}) == QString::number(number));
    }
    roundtrip(Missing{}, {Type::String});
    roundtrip(std::int32_t{0}, {Type::Int});
    roundtrip(false, {Type::Bool});
    roundtrip(std::string{}, {Type::String});
    roundtrip(std::string("中文 \"引号\"\nC:\\Images\\null"), {Type::String});
    roundtrip(1.25, {Type::Double});
    roundtrip(DataRef<Image>(Image{}), {Type::Image});
    roundtrip(Point::fromNested({{{1.25, 2.5}}, {}, {{3, 4}}}), {Type::Point});
    roundtrip(Line::fromNested({{{1, 2, 3, 4}}}), {Type::Line});
    roundtrip(Rectangle::fromNested({{}, {{16777217.125, -2.5, 3.75, 4.5, 17.5}}}), {Type::Rectangle});
    roundtrip(Circle::fromNested({{}, {{2, 3, 1}}}), {Type::Circle});
    roundtrip(Polygon::fromNested({{{0, 0, 3, 0, 3, 2}}}), {Type::Polygon});
    const auto emptyRoi = ValueJson::parse("[]", {Type::Circle});
    const auto emptyGroup = ValueJson::parse("[[]]", {Type::Circle});
    roundtrip(emptyRoi, {Type::Circle});
    roundtrip(emptyGroup, {Type::Circle});
    assert(!equalValues(emptyRoi, emptyGroup));
    for (const auto invalid : {"", "1,2", "1 trailing", "~", "yes", "[1,]", "NaN", "Infinity", ".nan"})
        rejects([&] { ValueJson::parse(invalid, {Type::Double}); });
    for (const auto invalid : {"true", "\"17\"", "1.5", "1.0", "1e2", "2147483648", "-2147483649"})
    {
        rejects([&] { ValueJson::parse(invalid, {Type::Int}); });
        rejects([&] { ValueJson::parse('[' + QString(invalid) + ']', {Type::Array, DType::Int, 1}); });
    }
    rejects([] { ValueJson::parse("1", {Type::Bool}); });
    rejects([] { ValueJson::parse("false", {Type::String}); });
    rejects([] { ValueJson::decode(QJsonValue::Undefined, {Type::Int}); });
    rejects([] { ValueJson::parse(R"({"shape":[1],"data":[1]})", {Type::Array, DType::Int, 1}); });
    rejects([] { ValueJson::parse("[[1]]", {Type::Array, DType::Int, 1}); });
    rejects([] { ValueJson::parse("[1]", {Type::Array, DType::Bool, 1}); });
    rejects([] { ValueJson::parse("[1]", {Type::Array, DType::String, 1}); });
    for (const auto invalid : {"[1,2,3]", "[[[1,2]]]", "[[[1,2,-1]]]", "[[[1,2,3,4]]]"})
        rejects([&] { ValueJson::parse(invalid, {Type::Circle}); });
    rejects([] { ValueJson::parse("[1]", {Type::Image}); });
    for (const auto old : {"NumericArray", "StringArray", "ImageBatch", "Rect", "RoiBatch", "ROI", "Unknown", "float", "int32[]", "float64[]", "int[][][][][]"})
        rejects([&] { ValueJson::decodeType(QJsonValue(old)); });
    rejects([] { ValueJson::decodeType(QJsonObject{{"type", "array"}, {"dtype", "double"}, {"rank", 1}}); });
    assert(ValueJson::decodeTypeToken(ValueJson::encodeTypeToken(type)) == type);
    assert(ValueJson::decodeTypeToken(ValueJson::encodeTypeToken({Type::Circle})) == TypeSpec{Type::Circle});
    for (const auto number : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(),
                              -std::numeric_limits<double>::infinity()})
    {
        rejects([&] { ValueJson::text(number, {Type::Double}); });
        const auto display = ValueJson::encode(number, {Type::Double}, ValueJson::Purpose::Display).toObject();
        assert(display.value("type") == "Double" && display.value("non_finite").isString());
        rejects([&] { ValueJson::decode(display, {Type::Double}); });
    }
    const TypeSpec  floating{Type::Array, DType::Double, 2};
    const PortValue mixed = Array::fromNested(NestedVector<double, 2>{
        {0, std::numeric_limits<double>::infinity(), 2},
        {}
    });
    rejects([&] { ValueJson::text(mixed, floating); });
    const auto display = ValueJson::encode(mixed, floating, ValueJson::Purpose::Display).toArray();
    const auto data    = display[0].toArray();
    assert(display[1].toArray().isEmpty() && data.size() == 3 && data[0].toInteger() == 0 && data[2].toInteger() == 2);
    assert(data[1].toObject().value("type") == "double" && data[1].toObject().value("non_finite") == "Infinity");
    rejects([&] { ValueJson::decode(display, floating); });
    const PortValue images = DataRef<Image>(Image{cv::Mat(2, 3, CV_8UC1, cv::Scalar(7))});
    rejects([&] { (void)ValueJson::text(images, {Type::Image}); });
    TrainingSet set;
    set.images.emplace(4, trainingFrame(4, cv::Mat(3, 5, CV_16UC3, cv::Scalar(1000, 2000, 3000)), ColorOrder::BGR));
    set.records.emplace(8, TrainingRecord{8, 4, {{0, std::int32_t{123456789}},
        {1, Direction::fromNested({{{10, 20, 30, 90}}})}}});
    set.records.emplace(9, TrainingRecord{9, std::nullopt, {{0, std::string{}}}});
    const auto encodedSet = ValueJson::text(DataRef<TrainingSet>(set), {Type::TrainingSet});
    const auto restoredSet = std::get<DataRef<TrainingSet>>(ValueJson::parse(encodedSet, {Type::TrainingSet}));
    assert(restoredSet.get().images.at(4).pixels.empty());
    assert(restoredSet.get().images.at(4).colorOrder == ColorOrder::BGR);
    assert(std::get<std::int32_t>(restoredSet.get().records.at(8).fields.at(0)) == 123456789);
    assert(!restoredSet.get().records.at(9).imageId);
    const PortValue emptyImages = DataRef<Image>(Image{});
    assert(ValueJson::encode(emptyImages, {Type::Image}, ValueJson::Purpose::Display).toArray().isEmpty());
    rejects([&] { (void)ValueJson::encode(images, {Type::Image}, ValueJson::Purpose::Display); });
    std::cout << "16 native nested array types, bracket type strings, int32 lexemes and explicit display descriptions\n";
}
