#include "ui/DocumentationLauncher.h"
#include "log/LogService.h"
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace visionrt {
namespace {
DocumentationOpenResult openRelativeDocument(const std::filesystem::path &directory, const QString &relative,
                                             const DocumentationUrlOpener &opener)
{
    const QFileInfo info(QDir(directory), relative);
    if (!info.isFile() || !info.isReadable()) {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("说明文档不可用：%1").arg(info.absoluteFilePath()));
        return {false, DocumentationOpenError::Unavailable, info.absoluteFilePath(), QStringLiteral("说明文档不可用，请重新安装完整程序。")};
    }
    const auto target = info.canonicalFilePath();
    const auto url = QUrl::fromLocalFile(target);
    if (!(opener ? opener(url) : QDesktopServices::openUrl(url))) {
        LogService::write(LogLevel::Warn, LogSource::Ui, QStringLiteral("系统拒绝打开说明文档：%1").arg(target));
        return {false, DocumentationOpenError::OpenRejected, target, QStringLiteral("无法打开说明文档，请检查 HTML 文件的默认打开方式。")};
    }
    LogService::write(LogLevel::Info, LogSource::Ui, QStringLiteral("已打开说明文档：%1").arg(target));
    return {true, DocumentationOpenError::None, target, {}};
}
} // namespace

DocumentationOpenResult openDocumentationEntry(const std::filesystem::path &directory, const DocumentationUrlOpener &opener)
{
    return openRelativeDocument(directory, QStringLiteral(VISIONRT_DOC_REL_PATH), opener);
}

DocumentationOpenResult openToolDocumentationEntry(const std::filesystem::path &directory, const QString &toolId,
                                                    const DocumentationUrlOpener &opener)
{
    static const QRegularExpression id(QRegularExpression::anchoredPattern(QStringLiteral(R"([\w-]+(?:\.[\w-]+)*)")), QRegularExpression::UseUnicodePropertiesOption);
    if (!id.match(toolId).hasMatch())
        return {false, DocumentationOpenError::Unavailable, {}, QStringLiteral("工具文档标识无效。")};
    return openRelativeDocument(directory, QStringLiteral(VISIONRT_TOOL_DOC_REL_PATTERN).replace(QStringLiteral("{tool_id}"), toolId), opener);
}
} // namespace visionrt
