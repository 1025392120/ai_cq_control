#include "PathReplacement.h"
#include "OperationLogger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSet>
#include <QTextCodec>
#include <QUuid>
#include <algorithm>

namespace {
struct Edit {
    QString relative;
    QString error;
    QByteArray original;
    QByteArray edited;
    QStringList changes;
    QStringList roots;
    int replacements = 0;
    int status = 0;
    QString message;
};

QString coloredBlock(const QString &text, const QString &color)
{
    return QStringLiteral("<p style=\"color:%1;\">%2</p>").arg(color,
        text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br/>")));
}

QString normalizedRoot(QString path)
{
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return QDir::cleanPath(path).toCaseFolded();
}

QString escapedRoot(QString root)
{
    root.replace(QLatin1Char('\\'), QLatin1Char('/'));
    QStringList parts = root.split(QLatin1Char('/'));
    // 分段转义，避免 escape 将斜杠前置转义后破坏随后生成的分隔符表达式。
    for (QString &part : parts)
        part = QRegularExpression::escape(part);
    return parts.join(QStringLiteral("[\\\\/]"));
}

QRegularExpression rootPattern(const VersionInfo &version)
{
    QStringList alternatives;
    QStringList roots = version.legacyServerRoots;
    roots << version.serverDir;
    std::sort(roots.begin(), roots.end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });
    for (const QString &root : roots)
        alternatives << escapedRoot(root);
    // 识别任意旧运行目录（盘符或 UNC）下的完整 Mirserver 根目录。
    alternatives << QStringLiteral(R"((?:[A-Za-z]:[\\/]|[\\/]{2})(?:[^\r\n="';,|]*?[\\/])?Mirserver(?:-[^\\/\r\n="';,|]+)?)");
    return QRegularExpression(QStringLiteral("(?:%1)(?=[\\\\/\"';,|\\s]|$)").arg(alternatives.join(QLatin1Char('|'))),
                              QRegularExpression::CaseInsensitiveOption);
}

QRegularExpression setupRootPattern(const QStringList &lines, const QRegularExpression &pattern,
                                    QSet<int> *directoryLines)
{
    static const QRegularExpression section(QStringLiteral(R"(^[ \t]*\[([^\]]+)\][ \t]*\r?$)"));
    static const QRegularExpression directory(QStringLiteral(
        R"(^[ \t]*(?:IDDBDir|FDBDir|GuildDir|BackupDir|DataDir|BigBagDir|SabukDir|OtherSourceDir[0-9]+)[ \t]*=[ \t]*"?([^"\r\n]+))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression root(QStringLiteral(
        R"(^((?:[A-Za-z]:[\\/]|[\\/]{2})[^\r\n]*?)[\\/](?:LoginSrv|DBServer|Mir200|LogServer)(?=[\\/]|$))"),
        QRegularExpression::CaseInsensitiveOption);
    QStringList roots;
    bool inSetup = false;
    for (int i = 0; i < lines.size(); ++i) {
        const auto heading = section.match(lines.at(i));
        if (heading.hasMatch()) {
            inSetup = heading.captured(1).compare(QStringLiteral("Setup"), Qt::CaseInsensitive) == 0;
            continue;
        }
        if (!inSetup)
            continue;
        const auto value = directory.match(lines.at(i));
        if (!value.hasMatch())
            continue;
        directoryLines->insert(i);
        const auto match = root.match(value.captured(1).trimmed());
        if (match.hasMatch() && !roots.contains(match.captured(1), Qt::CaseInsensitive))
            roots << match.captured(1);
    }
    // 备份配置允许根目录不叫 MirServer；仅在已知目录字段内替换，保留工具路径和其他节的设置。
    std::sort(roots.begin(), roots.end(), [](const QString &a, const QString &b) { return a.size() > b.size(); });
    QStringList alternatives;
    for (const QString &value : roots)
        alternatives << escapedRoot(value);
    if (alternatives.isEmpty())
        return pattern;
    return QRegularExpression(QStringLiteral("(?:%1|(?:%2)(?=[\\\\/\"';,|\\s]|$))")
        .arg(pattern.pattern(), alternatives.join(QLatin1Char('|'))), pattern.patternOptions());
}

bool readBack(const QString &path, const QByteArray &expected, QString *error)
{
    QByteArray actual;
    if (!FileOperations::read(path, &actual, error))
        return false;
    if (actual == expected)
        return true;
    *error = QStringLiteral("当前文件与预期内容不一致：%1").arg(QDir::toNativeSeparators(path));
    return false;
}

bool prepare(Edit *edit, const QDir &server, const QRegularExpression &pattern,
             const QString &destination, QString *error)
{
    const QString path = server.filePath(edit->relative);
    if (!FileOperations::read(path, &edit->original, error))
        return false;
    QByteArray bom;
    const char *encoding = "UTF-8";
    if (edit->original.startsWith(QByteArray::fromHex("efbbbf"))) {
        bom = edit->original.left(3);
    } else if (edit->original.startsWith(QByteArray::fromHex("fffe"))) {
        bom = edit->original.left(2);
        encoding = "UTF-16LE";
    } else if (edit->original.startsWith(QByteArray::fromHex("feff"))) {
        bom = edit->original.left(2);
        encoding = "UTF-16BE";
    }
    const QByteArray body = edit->original.mid(bom.size());
    QTextCodec *codec = QTextCodec::codecForName(encoding);
    QTextCodec::ConverterState decode(QTextCodec::IgnoreHeader);
    QString text = codec->toUnicode(body.constData(), body.size(), &decode);
    if (bom.isEmpty() && (decode.invalidChars || decode.remainingChars)) {
        codec = QTextCodec::codecForName("GB18030");
        text = codec->toUnicode(body);
    } else if (bom.isEmpty()) {
        // 无 BOM 且全 ASCII 的旧引擎配置按 GB 系列编码写入新路径。
        bool ascii = true;
        for (unsigned char byte : body)
            ascii = ascii && byte < 128;
        if (ascii)
            codec = QTextCodec::codecForName("GB18030");
    }
    QTextCodec::ConverterState check(QTextCodec::IgnoreHeader);
    if (codec->fromUnicode(text.constData(), text.size(), &check) != body) {
        *error = QStringLiteral("无法保留配置文件的原始编码：%1").arg(path);
        return false;
    }

    QStringList lines = text.split(QLatin1Char('\n'));
    QSet<int> setupDirectoryLines;
    const auto setupPattern = edit->relative.compare(QStringLiteral("Setup.ini"), Qt::CaseInsensitive) == 0
        ? setupRootPattern(lines, pattern, &setupDirectoryLines) : pattern;
    for (int i = 0; i < lines.size(); ++i) {
        const QString before = lines.at(i);
        auto matches = (setupDirectoryLines.contains(i) ? setupPattern : pattern).globalMatch(before);
        QString after;
        int previous = 0;
        while (matches.hasNext()) {
            const auto match = matches.next();
            const QString root = match.captured();
            if (!edit->roots.contains(root))
                edit->roots << root;
            if (normalizedRoot(root) == normalizedRoot(destination))
                continue;
            after += before.mid(previous, match.capturedStart() - previous) + destination;
            previous = match.capturedEnd();
            ++edit->replacements;
        }
        if (previous == 0)
            continue;
        after += before.mid(previous);
        lines[i] = after;
        QString beforeDisplay = before;
        QString afterDisplay = after;
        if (beforeDisplay.endsWith(QLatin1Char('\r')))
            beforeDisplay.chop(1);
        if (afterDisplay.endsWith(QLatin1Char('\r')))
            afterDisplay.chop(1);
        edit->changes << QStringLiteral("第 %1 行\n  替换前  %2\n  替换后  %3")
                             .arg(i + 1).arg(beforeDisplay, afterDisplay);
    }
    if (edit->changes.isEmpty()) {
        edit->edited = edit->original;
        return true;
    }
    text = lines.join(QLatin1Char('\n'));
    QTextCodec::ConverterState encode(QTextCodec::IgnoreHeader);
    edit->edited = bom + codec->fromUnicode(text.constData(), text.size(), &encode);
    if (encode.invalidChars == 0)
        return true;
    *error = QStringLiteral("目标路径含有原配置编码无法保存的字符：%1").arg(path);
    return false;
}

bool rollback(const QDir &backup, const QDir &server, const QJsonArray &files,
              const QStringList &allowedFiles, const OperationLogger &log, QString *error)
{
    QStringList errors;
    for (const QJsonValue &entry : files) {
        const QString relative = entry.toString();
        if (!allowedFiles.contains(relative)) {
            errors << QStringLiteral("恢复记录中包含未知配置文件。");
            continue;
        }
        const QString target = server.filePath(relative);
        QByteArray original, edited, actual;
        QString reason;
        if (!FileOperations::read(backup.filePath(QStringLiteral("Original/") + relative), &original, &reason) ||
            !FileOperations::read(backup.filePath(QStringLiteral("Updated/") + relative), &edited, &reason) ||
            !FileOperations::read(target, &actual, &reason)) {
            errors << reason;
        } else if (actual == original) {
            log.write(QStringLiteral("回滚"), QStringLiteral("原内容已保留：%1").arg(target));
        } else if (actual != edited) {
            errors << QStringLiteral("文件在操作期间被外部修改，已保留当前文件和备份：%1").arg(target);
        } else if (FileOperations::write(target, original, &reason) && readBack(target, original, &reason)) {
            log.write(QStringLiteral("回滚"), QStringLiteral("已还原：%1").arg(target));
        } else {
            errors << reason;
        }
    }
    *error = errors.join(QLatin1Char('\n'));
    return errors.isEmpty();
}
}

const QStringList &PathReplacement::targetFiles()
{
    return VersionInfo::defaultPathFiles();
}

PathInspection PathReplacement::inspect(const VersionInfo &version)
{
    PathInspection result;
    if (version.pathReplacementFiles.isEmpty()) {
        result.status = 3;
        result.message = version.pathConfigurationMessage;
        result.htmlPaths = coloredBlock(result.message, QStringLiteral("#BA455A"));
        return result;
    }
    const QDir server(version.serverDir);
    const QString destination = QDir::toNativeSeparators(server.absolutePath());
    QStringList details, htmlDetails, errors;
    int replacements = 0;
    const auto pattern = rootPattern(version);
    for (const QString &relative : version.pathReplacementFiles) {
        Edit edit;
        edit.relative = relative;
        if (prepare(&edit, server, pattern, destination, &edit.error) && edit.roots.isEmpty())
            edit.error = QStringLiteral("未识别到服务端绝对路径，请检查配置。");
        if (!edit.error.isEmpty())
            errors << relative + QStringLiteral("：") + edit.error;
        const QString message = !edit.error.isEmpty() ? edit.error : edit.replacements
            ? QStringLiteral("需要替换 %1 处路径。").arg(edit.replacements) : QStringLiteral("路径一致，无需替换。");
        QString detail = relative + QLatin1Char('\n') +
            (edit.roots.isEmpty() ? QStringLiteral("  未识别到路径") : QStringLiteral("  ") + edit.roots.join(QStringLiteral("\n  ")));
        if (!edit.error.isEmpty())
            detail += QLatin1Char('\n') + edit.error;
        details << detail;
        htmlDetails << coloredBlock(detail, !edit.error.isEmpty() ? QStringLiteral("#BA455A")
            : edit.replacements ? QStringLiteral("#365362") : QStringLiteral("#198568"));
        result.files.append(QVariantMap{{"file", relative}, {"status", !edit.error.isEmpty() ? 3 : edit.replacements ? 0 : 2},
                                        {"message", message}, {"replacements", edit.replacements}});
        replacements += edit.replacements;
    }
    result.paths = details.join(QLatin1Char('\n'));
    result.htmlPaths = htmlDetails.join(QString());
    result.status = !errors.isEmpty() ? 3 : replacements ? 2 : 1;
    result.message = !errors.isEmpty()
        ? QStringLiteral("检查完成：%1 个文件检查失败；其余文件仍可独立替换。\n%2").arg(errors.size()).arg(errors.join(QLatin1Char('\n')))
        : replacements ? QStringLiteral("需要替换：发现 %1 处旧路径，请点击路径替换。").arg(replacements)
        : QStringLiteral("不需要替换：%1 个文件中的路径与当前服务端目录一致。").arg(version.pathReplacementFiles.size());
    return result;
}

PathReplacementResult PathReplacement::run(const QString &appDir, const VersionInfo &version)
{
    const OperationLogger log(appDir, QStringLiteral("path_replacement"), version.name);
    const QDir server(version.serverDir);
    const QString destination = QDir::toNativeSeparators(server.absolutePath());
    const QDir data(QDir(appDir).filePath(QStringLiteral("PathBackups/") + version.id));
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDir backup(data.filePath(id));
    QString heading = QStringLiteral("版本  %1\n服务端目录  %2").arg(version.name, destination);
    if (!version.pathConfigurationMessage.isEmpty())
        heading += QLatin1Char('\n') + version.pathConfigurationMessage;
    if (version.pathReplacementFiles.isEmpty()) {
        log.write(QStringLiteral("失败"), version.pathConfigurationMessage);
        return {{false, log.withPath(version.pathConfigurationMessage)}, heading,
                coloredBlock(heading, QStringLiteral("#BA455A")), {}};
    }
    QVector<Edit> edits;
    for (const QString &relative : version.pathReplacementFiles) {
        Edit edit;
        edit.relative = relative;
        edits.append(edit);
    }
    log.write(QStringLiteral("开始"), destination);
    const auto failFile = [&](Edit &edit, const QString &reason) {
        edit.status = 3;
        edit.error = reason;
        edit.message = reason;
        log.write(QStringLiteral("文件失败"), edit.relative + QLatin1Char('\n') + reason);
    };
    const auto finish = [&]() {
        PathReplacementResult result;
        QStringList details{heading}, htmlDetails{coloredBlock(heading, QStringLiteral("#365362"))};
        QStringList succeeded, failures;
        int written = 0, count = 0;
        for (const Edit &edit : edits) {
            const bool success = edit.status == 2;
            if (success) {
                succeeded << edit.relative;
                if (edit.replacements > 0) {
                    ++written;
                    count += edit.replacements;
                }
            } else {
                failures << edit.relative + QStringLiteral("：") + edit.message;
            }
            result.files.append(QVariantMap{{"file", edit.relative}, {"status", edit.status}, {"message", edit.message},
                                            {"replacements", edit.replacements}});
            QString detail = QStringLiteral("%1（%2 处路径）\n结果  %3\n%4")
                .arg(edit.relative).arg(edit.replacements).arg(success ? QStringLiteral("成功") : QStringLiteral("失败"), edit.message);
            for (const QString &change : edit.changes) {
                detail += QLatin1Char('\n') + change + QStringLiteral("\n  结果  ") +
                    (success ? QStringLiteral("成功") : QStringLiteral("失败，替换后内容未成功提交"));
            }
            details << detail;
            htmlDetails << coloredBlock(detail, success ? QStringLiteral("#198568") : QStringLiteral("#BA455A"));
            log.write(success ? QStringLiteral("文件成功") : QStringLiteral("文件失败"), detail);
        }
        const QString summary = QStringLiteral("已检查 %1 个指定文件：成功 %2 个，失败 %3 个；实际写入 %4 个文件，替换并验证 %5 处路径。")
            .arg(edits.size()).arg(succeeded.size()).arg(failures.size()).arg(written).arg(count);
        QString message = summary;
        if (failures.isEmpty() && !written)
            message += QStringLiteral("\n未发现需要替换的旧路径。");
        if (!succeeded.isEmpty())
            message += QStringLiteral("\n成功文件：") + succeeded.join(QStringLiteral("、"));
        if (!failures.isEmpty())
            message += QStringLiteral("\n失败文件：\n") + failures.join(QLatin1Char('\n'));
        const QString backupMessage = QStringLiteral("备份目录  %1").arg(QDir::toNativeSeparators(backup.absolutePath()));
        if (written > 0) {
            details << backupMessage;
            htmlDetails << coloredBlock(backupMessage, QStringLiteral("#365362"));
        }
        details << QStringLiteral("操作结果  ") +
            (failures.isEmpty() ? QStringLiteral("成功") : succeeded.isEmpty() ? QStringLiteral("失败") : QStringLiteral("部分成功"));
        details << message << log.withPath(QString());
        htmlDetails << coloredBlock(summary, failures.isEmpty() ? QStringLiteral("#198568") : QStringLiteral("#BA455A"));
        if (!succeeded.isEmpty())
            htmlDetails << coloredBlock(QStringLiteral("成功文件：") + succeeded.join(QStringLiteral("、")), QStringLiteral("#198568"));
        if (!failures.isEmpty())
            htmlDetails << coloredBlock(QStringLiteral("失败文件：\n") + failures.join(QLatin1Char('\n')), QStringLiteral("#BA455A"));
        htmlDetails << coloredBlock(log.withPath(QString()), QStringLiteral("#365362"));
        result.operation = {failures.isEmpty(), log.withPath(message)};
        result.report = details.join(QStringLiteral("\n\n"));
        result.htmlReport = htmlDetails.join(QString());
        log.write(failures.isEmpty() ? QStringLiteral("成功") : QStringLiteral("存在失败文件"), message);
        return result;
    };

    QString commonError;
    if (!QDir().mkpath(data.absolutePath()))
        commonError = QStringLiteral("无法创建路径备份目录：%1").arg(data.absolutePath());
    QLockFile lock(QDir(data.absolutePath() + QStringLiteral("/..")).filePath(QStringLiteral("replace.lock")));
    lock.setStaleLockTime(0);
    if (commonError.isEmpty() && !lock.tryLock(0))
        commonError = QStringLiteral("有路径替换正在执行，或备份目录不可写。");
    if (!commonError.isEmpty()) {
        for (Edit &edit : edits) failFile(edit, commonError);
        return finish();
    }

    const auto pattern = rootPattern(version);
    for (Edit &edit : edits) {
        QString error;
        // 恢复记录按文件隔离，当前文件未恢复时仍继续处理其他文件。
        const QString journalPath = data.filePath(QStringLiteral("Pending/") + edit.relative + QStringLiteral(".json"));
        if (QFileInfo::exists(journalPath)) {
            QByteArray bytes;
            if (!FileOperations::read(journalPath, &bytes, &error)) {
                failFile(edit, error);
                continue;
            }
            const QJsonObject pending = QJsonDocument::fromJson(bytes).object();
            const QString pendingId = pending.value(QStringLiteral("id")).toString();
            const QJsonArray files = pending.value(QStringLiteral("files")).toArray();
            if (QUuid(pendingId).isNull() || pendingId != QUuid(pendingId).toString(QUuid::WithoutBraces) ||
                files.size() != 1 || files.first().toString() != edit.relative ||
                pending.value(QStringLiteral("serverDir")).toString() != destination) {
                failFile(edit, QStringLiteral("该文件的路径替换恢复记录无效或服务端目录已改变：%1").arg(journalPath));
                continue;
            }
            if (!rollback(QDir(data.filePath(pendingId)), server, files, version.pathReplacementFiles, log, &error) || !QFile::remove(journalPath)) {
                failFile(edit, QStringLiteral("该文件上次替换尚未恢复，记录已保留：%1\n%2").arg(journalPath, error));
                continue;
            }
        }

        if (!prepare(&edit, server, pattern, destination, &error)) {
            failFile(edit, QStringLiteral("读取或预检失败：") + error);
            continue;
        }
        if (edit.roots.isEmpty()) {
            failFile(edit, QStringLiteral("未识别到服务端绝对路径，请检查配置。"));
            continue;
        }
        if (edit.replacements == 0) {
            edit.status = 2;
            edit.message = QStringLiteral("路径与当前服务端目录一致，无需替换。");
            continue;
        }

        const QString original = backup.filePath(QStringLiteral("Original/") + edit.relative);
        const QString updated = backup.filePath(QStringLiteral("Updated/") + edit.relative);
        if (!FileOperations::write(original, edit.original, &error) || !readBack(original, edit.original, &error) ||
            !FileOperations::write(updated, edit.edited, &error) || !readBack(updated, edit.edited, &error)) {
            failFile(edit, QStringLiteral("该文件备份写入或校验失败，原文件未改动。\n") + error);
            continue;
        }
        const QJsonArray files{edit.relative};
        const QJsonObject pending{{QStringLiteral("id"), id}, {QStringLiteral("serverDir"), destination},
                                  {QStringLiteral("files"), files}};
        if (!FileOperations::write(journalPath, QJsonDocument(pending).toJson(), &error)) {
            failFile(edit, QStringLiteral("无法写入该文件的恢复记录，原文件未改动。\n") + error);
            continue;
        }
        const QString path = server.filePath(edit.relative);
        if (!readBack(path, edit.original, &error)) {
            if (!QFile::remove(journalPath))
                error += QStringLiteral("\n无法清除该文件的恢复记录：") + journalPath;
            failFile(edit, QStringLiteral("写入前校验失败，保留当前文件。\n") + error);
            continue;
        }
        const bool written = FileOperations::write(path, edit.edited, &error) && readBack(path, edit.edited, &error);
        if (!written || !QFile::remove(journalPath)) {
            const QString reason = written ? QStringLiteral("无法提交该文件的路径替换记录。") : error;
            QString recoveryError;
            const bool restored = rollback(backup, server, files, version.pathReplacementFiles, log, &recoveryError) && QFile::remove(journalPath);
            failFile(edit, reason + QLatin1Char('\n') + (restored
                ? QStringLiteral("仅此文件已回滚，其他文件继续独立处理。")
                : QStringLiteral("此文件回滚未完成，恢复记录已保留：%1\n%2").arg(journalPath, recoveryError)));
            continue;
        }
        edit.status = 2;
        edit.message = QStringLiteral("已替换并验证 %1 处路径。").arg(edit.replacements);
    }
    return finish();
}
