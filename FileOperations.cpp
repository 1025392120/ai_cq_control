#include "FileOperations.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
bool fail(QString *error, const QString &path, const QString &reason)
{
    *error = QDir::toNativeSeparators(path) + QStringLiteral("\n") + reason;
    return false;
}

bool makeParent(const QString &path, QString *error)
{
    const QString parent = QFileInfo(path).absolutePath();
    return QDir().mkpath(parent) || fail(error, parent, QStringLiteral("无法创建目录。"));
}

#ifdef Q_OS_WIN
QString systemError(DWORD code)
{
    wchar_t message[512] = {};
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                                      nullptr, code, 0, message, 512, nullptr);
    return QStringLiteral("Windows 错误 %1：%2").arg(code).arg(
        QString::fromWCharArray(message, int(size)).trimmed());
}
#endif
}

bool FileOperations::isRelativePath(const QString &path)
{
    static const QRegularExpression invalid(QStringLiteral(R"([\\:"<>|?*\x00-\x1f])"));
    static const QRegularExpression device(
        QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9¹²³]|LPT[1-9¹²³])(?:\.|$))"),
        QRegularExpression::CaseInsensitiveOption);
    if (path.isEmpty() || path.contains(invalid))
        return false;
    for (const QString &part : path.split(QLatin1Char('/'))) {
        if (part.isEmpty() || part.endsWith(QLatin1Char('.')) ||
            part.endsWith(QLatin1Char(' ')) || part.contains(device))
            return false;
    }
    return true;
}

bool FileOperations::read(const QString &path, QByteArray *data, QString *error)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return fail(error, path, input.errorString());
    *data = input.readAll();
    return input.error() == QFileDevice::NoError || fail(error, path, input.errorString());
}

bool FileOperations::write(const QString &path, const QByteArray &data, QString *error)
{
    if (!makeParent(path, error))
        return false;
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly) || output.write(data) != data.size() || !output.commit())
        return fail(error, path, output.errorString());
    return true;
}

QByteArray FileOperations::sha256(const QString &path, QString *error)
{
    QFile file(path);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (file.open(QIODevice::ReadOnly) && digest.addData(&file))
        return digest.result();
    fail(error, path, file.errorString());
    return {};
}

bool FileOperations::copyVerified(const QString &source, const QString &target,
                                  const QByteArray &expected, QString *error)
{
    QFile input(source);
    if (!input.open(QIODevice::ReadOnly))
        return fail(error, source, input.errorString());
    if (!makeParent(target, error))
        return false;
    QSaveFile output(target);
    if (!output.open(QIODevice::WriteOnly))
        return fail(error, target, output.errorString());
    QCryptographicHash digest(QCryptographicHash::Sha256);
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 length;
    while ((length = input.read(buffer.data(), buffer.size())) > 0) {
        digest.addData(buffer.constData(), int(length));
        if (output.write(buffer.constData(), length) != length)
            return fail(error, target, output.errorString());
    }
    if (length < 0)
        return fail(error, source, input.errorString());
    if (digest.result() != expected)
        return fail(error, source, QStringLiteral("复制时源文件 SHA-256 发生变化。"));
    if (!output.commit())
        return fail(error, target, output.errorString());
    if (sha256(target, error) == expected)
        return true;
    return fail(error, target, QStringLiteral("写入后的 SHA-256 校验失败。"));
}

bool FileOperations::moveReplace(const QString &source, const QString &target, QString *error)
{
    if (!makeParent(target, error))
        return false;
#ifdef Q_OS_WIN
    const QString from = QDir::toNativeSeparators(source);
    const QString to = QDir::toNativeSeparators(target);
    if (MoveFileExW(reinterpret_cast<LPCWSTR>(from.utf16()),
                    reinterpret_cast<LPCWSTR>(to.utf16()),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    return fail(error, source + QStringLiteral(" → ") + target, systemError(GetLastError()));
#else
    QFile file(source);
    return file.rename(target) || fail(error, source, file.errorString());
#endif
}

bool FileOperations::canChange(const QString &path, QString *error)
{
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(path);
    const HANDLE file = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                                    GENERIC_READ | DELETE, 0, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return fail(error, path, systemError(GetLastError()));
    CloseHandle(file);
#endif
    return true;
}

bool FileOperations::isLink(const QString &path)
{
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(path);
    const DWORD attributes = GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    return QFileInfo(path).isSymLink();
#endif
}
