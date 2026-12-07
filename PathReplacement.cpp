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
};

QString normalizedRoot(QString path)
{
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return QDir::cleanPath(path).toCaseFolded();
}

QRegularExpression rootPattern(const VersionInfo &version)
{
    QStringList alternatives;
    QStringList roots = version.legacyServerRoots;
    roots << version.serverDir;
    std::sort(roots.begin(), roots.end(), [](const QString &a, const QString &b) {
        return a.size() > b.size();
    });
    for (QString root : roots) {
        root.replace(QLatin1Char('\\'), QLatin1Char('/'));
        QString escaped = QRegularExpression::escape(root);
        escaped.replace(QLatin1Char('/'), QStringLiteral("[\\\\/]"));
        alternatives << escaped;
    }
    // 识别任意旧运行目录（盘符或 UNC）下的完整 Mirserver 根目录。
    alternatives << QStringLiteral(R"((?:[A-Za-z]:[\\/]|[\\/]{2})(?:[^\r\n="';,|]*?[\\/])?Mirserver(?:-[^\\/\r\n="';,|]+)?)");
    return QRegularExpression(QStringLiteral("(?:%1)(?=[\\\\/\"';,|\\s]|$)").arg(alternatives.join(QLatin1Char('|'))),
                              QRegularExpression::CaseInsensitiveOption);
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
    for (int i = 0; i < lines.size(); ++i) {
        const QString before = lines.at(i);
        auto matches = pattern.globalMatch(before);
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
              const OperationLogger &log, QString *error)
{
    QStringList errors;
    for (const QJsonValue &entry : files) {
        const QString relative = entry.toString();
        if (!PathReplacement::targetFiles().contains(relative)) {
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
    static const QStringList files{QStringLiteral("Setup.ini"), QStringLiteral("Config.ini"),
                                   QStringLiteral("DBServer/dbsrc.ini"), QStringLiteral("Mir200/!Setup.txt")};
    return files;
}

PathInspection PathReplacement::inspect(const VersionInfo &version)
{
    PathInspection result;
    const QDir server(version.serverDir);
    const QString destination = QDir::toNativeSeparators(server.absolutePath());
    QStringList details, errors;
    int replacements = 0;
    const auto pattern = rootPattern(version);
    for (const QString &relative : targetFiles()) {
        Edit edit;
        edit.relative = relative;
        if (!prepare(&edit, server, pattern, destination, &edit.error))
            errors << relative + QStringLiteral("：") + edit.error;
        else if (edit.roots.isEmpty())
            errors << relative + QStringLiteral("：未识别到服务端绝对路径，请检查配置。");
        details << relative + QLatin1Char('\n') +
            (edit.roots.isEmpty() ? QStringLiteral("  未识别到路径") : QStringLiteral("  ") + edit.roots.join(QStringLiteral("\n  ")));
        replacements += edit.replacements;
    }
    result.paths = details.join(QLatin1Char('\n'));
    result.status = !errors.isEmpty() ? 3 : replacements ? 2 : 1;
    result.message = !errors.isEmpty() ? errors.join(QLatin1Char('\n')) : replacements
        ? QStringLiteral("需要替换：发现 %1 处旧路径，请点击路径替换。").arg(replacements)
        : QStringLiteral("不需要替换：四个文件中的路径与当前服务端目录一致。");
    return result;
}

PathReplacementResult PathReplacement::run(const QString &appDir, const VersionInfo &version)
{
    const OperationLogger log(appDir, QStringLiteral("path_replacement"), version.name);
    const QDir server(version.serverDir);
    const QString destination = QDir::toNativeSeparators(server.absolutePath());
    const QDir data(QDir(appDir).filePath(QStringLiteral("PathBackups/") + version.id));
    const QString journalPath = data.filePath(QStringLiteral("pending.json"));
    QStringList report = {QStringLiteral("版本  %1\n服务端目录  %2").arg(version.name, destination)};
    QVector<Edit> edits;
    const auto &configFiles = targetFiles();
    log.write(QStringLiteral("开始"), destination);
    const auto finish = [&](bool success, const QString &message) {
        const QString status = success ? QStringLiteral("成功") : QStringLiteral("失败");
        log.write(status, message);
        QStringList details = report;
        details << QStringLiteral("\n操作结果  %1\n%2").arg(status, message);
        for (const Edit &edit : edits) {
            details << QStringLiteral("\n%1（%2 处路径）").arg(edit.relative).arg(edit.replacements);
            if (!edit.error.isEmpty())
                details << QStringLiteral("预检失败  %1").arg(edit.error);
            else if (edit.changes.isEmpty())
                details << QStringLiteral("没有需要替换的路径。");
            for (const QString &change : edit.changes) {
                details << change + QStringLiteral("\n  结果  ") + status;
                log.write(status, edit.relative + QLatin1Char('\n') + change);
            }
        }
        details << log.withPath(QString());
        return PathReplacementResult{{success, log.withPath(message)}, details.join(QLatin1Char('\n'))};
    };

    if (!QDir().mkpath(data.absolutePath()))
        return finish(false, QStringLiteral("无法创建路径备份目录：%1").arg(data.absolutePath()));
    QLockFile lock(QDir(data.absolutePath() + QStringLiteral("/..")).filePath(QStringLiteral("replace.lock")));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0))
        return finish(false, QStringLiteral("有路径替换正在执行，或备份目录不可写。"));
    QString error;
    if (QFileInfo::exists(journalPath)) {
        QByteArray bytes;
        if (!FileOperations::read(journalPath, &bytes, &error))
            return finish(false, error);
        const QJsonObject pending = QJsonDocument::fromJson(bytes).object();
        const QString id = pending.value(QStringLiteral("id")).toString();
        const QJsonArray files = pending.value(QStringLiteral("files")).toArray();
        if (QUuid(id).isNull() || id != QUuid(id).toString(QUuid::WithoutBraces) || files.isEmpty() ||
            pending.value(QStringLiteral("serverDir")).toString() != destination)
            return finish(false, QStringLiteral("路径替换恢复记录无效或服务端目录已改变：%1").arg(journalPath));
        if (!rollback(QDir(data.filePath(id)), server, files, log, &error) || !QFile::remove(journalPath))
            return finish(false, QStringLiteral("上次路径替换尚未恢复：%1\n%2").arg(journalPath, error));
        report << QStringLiteral("上次未完成的替换已恢复。");
    }

    const QRegularExpression pattern = rootPattern(version);
    QStringList errors;
    int count = 0;
    QJsonArray files;
    for (const QString &relative : configFiles) {
        Edit edit;
        edit.relative = relative;
        const bool prepared = prepare(&edit, server, pattern, destination, &edit.error);
        if (prepared && edit.roots.isEmpty())
            edit.error = QStringLiteral("%1：未识别到服务端绝对路径，请检查配置。").arg(relative);
        if (!edit.error.isEmpty()) {
            errors << edit.error;
            log.write(QStringLiteral("预检失败"), edit.error);
        }
        count += edit.replacements;
        if (edit.replacements)
            files.append(relative);
        edits.append(edit);
    }
    if (!errors.isEmpty())
        return finish(false, QStringLiteral("配置预检失败，所有文件保持原样。\n%1").arg(errors.join(QLatin1Char('\n'))));
    if (!count)
        return finish(true, QStringLiteral("已检查 %1 个指定文件，未发现需要替换的旧路径。").arg(configFiles.size()));

    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QDir backup(data.filePath(id));
    report << QStringLiteral("备份目录  %1").arg(QDir::toNativeSeparators(backup.absolutePath()));
    for (const Edit &edit : edits) {
        if (edit.changes.isEmpty())
            continue;
        const QString original = backup.filePath(QStringLiteral("Original/") + edit.relative);
        const QString updated = backup.filePath(QStringLiteral("Updated/") + edit.relative);
        if (!FileOperations::write(original, edit.original, &error) || !readBack(original, edit.original, &error) ||
            !FileOperations::write(updated, edit.edited, &error) || !readBack(updated, edit.edited, &error))
            return finish(false, QStringLiteral("备份写入或校验失败，配置保持原样。\n%1").arg(error));
    }
    const QJsonObject pending{{QStringLiteral("id"), id}, {QStringLiteral("serverDir"), destination},
                              {QStringLiteral("files"), files}};
    if (!FileOperations::write(journalPath, QJsonDocument(pending).toJson(), &error))
        return finish(false, error);

    const auto undo = [&](const QString &reason) {
        QString recoveryError;
        const bool recovered = rollback(backup, server, files, log, &recoveryError) && QFile::remove(journalPath);
        const QString status = recovered ? QStringLiteral("已回滚，配置恢复为原内容。")
            : QStringLiteral("回滚未完成，恢复记录已保留：%1\n%2").arg(journalPath, recoveryError);
        return finish(false, reason + QLatin1Char('\n') + status);
    };
    for (const Edit &edit : edits) {
        if (edit.changes.isEmpty())
            continue;
        const QString path = server.filePath(edit.relative);
        if (!readBack(path, edit.original, &error) || !FileOperations::write(path, edit.edited, &error) ||
            !readBack(path, edit.edited, &error))
            return undo(error);
    }
    if (!QFile::remove(journalPath))
        return undo(QStringLiteral("无法提交路径替换记录。"));
    return finish(true, QStringLiteral("已检查 %1 个指定文件，实际写入 %2 个文件，替换并验证 %3 处路径。")
                      .arg(configFiles.size()).arg(files.size()).arg(count));
}
