#pragma once

#include <QDir>
#include <QFileInfo>

namespace brockdj::library {

inline QString resolveContainedMediaPath(const QString& root, QString relative, bool requireFile = true)
{
    const QFileInfo rootInfo(root);
    const QString canonicalRoot = rootInfo.canonicalFilePath();
    if (canonicalRoot.isEmpty() || !rootInfo.isDir())
        return {};

    relative.replace(u'\\', u'/');
    while (relative.startsWith(u'/'))
        relative = relative.mid(1);
    relative = QDir::cleanPath(relative);
    if (relative.isEmpty() || relative == QStringLiteral(".")
        || relative == QStringLiteral("..") || relative.startsWith(QLatin1String("../"))
        || QDir::isAbsolutePath(relative))
        return {};

    const QFileInfo candidateInfo(QDir(canonicalRoot).filePath(relative));
    QString candidate = candidateInfo.canonicalFilePath();
    if (candidate.isEmpty()) {
        if (requireFile)
            return {};
        candidate = QDir::cleanPath(candidateInfo.absoluteFilePath());
    }
    const QString rootPrefix = canonicalRoot.endsWith(u'/') ? canonicalRoot : canonicalRoot + u'/';
    if (candidate != canonicalRoot && !candidate.startsWith(rootPrefix))
        return {};
    if (requireFile && (!candidateInfo.isFile() || !candidateInfo.isReadable()))
        return {};
    return candidate;
}

} // namespace brockdj::library
