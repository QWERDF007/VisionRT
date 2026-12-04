#pragma once

#include "ui/Export.h"
#include <QUrl>
#include <filesystem>
#include <functional>

namespace visionrt {
enum class DocumentationOpenError { None, Unavailable, OpenRejected };
struct DocumentationOpenResult
{
    bool ok;
    DocumentationOpenError error;
    QString targetPath;
    QString userMessage;
};
using DocumentationUrlOpener = std::function<bool(const QUrl &)>;
VISIONRT_UI_API DocumentationOpenResult openDocumentationEntry(const std::filesystem::path &directory,
                                                                const DocumentationUrlOpener &opener = {});
VISIONRT_UI_API DocumentationOpenResult openToolDocumentationEntry(const std::filesystem::path &directory,
                                                                    const QString &toolId,
                                                                    const DocumentationUrlOpener &opener = {});
} // namespace visionrt
