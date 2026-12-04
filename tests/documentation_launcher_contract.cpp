#include "ui/DocumentationLauncher.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUrl>

using namespace visionrt;
int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    QDir root(temp.filePath(QStringLiteral("视觉 平台 #1 [测试]")));
    if (!root.mkpath("doc/tool_reference/tools")) return 1;
    QFile entry(root.filePath("doc/index.html"));
    QFile tool(root.filePath("doc/tool_reference/tools/ReadImage.html"));
    if (!entry.open(QIODevice::WriteOnly) || !tool.open(QIODevice::WriteOnly)) return 2;
    entry.close(); tool.close();
    const auto base = root.filesystemAbsolutePath();
    QUrl opened;
    auto capture = [&](const QUrl &url) { opened = url; return true; };
    if (!openDocumentationEntry(base, capture).ok || opened != QUrl::fromLocalFile(QFileInfo(entry).canonicalFilePath())) return 3;
    if (openDocumentationEntry(base, [](const QUrl &) { return false; }).error != DocumentationOpenError::OpenRejected) return 4;
    if (!openToolDocumentationEntry(base, "ReadImage", capture).ok || opened != QUrl::fromLocalFile(QFileInfo(tool).canonicalFilePath())) return 5;
    opened.clear();
    if (openToolDocumentationEntry(base, "../index", capture).ok || !opened.isEmpty()) return 6;
    if (!entry.remove() || openDocumentationEntry(base, capture).error != DocumentationOpenError::Unavailable || !opened.isEmpty()) return 7;
    if (!root.mkdir("doc/index.html") || openDocumentationEntry(base, capture).ok || !opened.isEmpty()) return 8;
    return 0;
}
