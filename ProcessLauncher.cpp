#include "ProcessLauncher.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>
#include <QVariant>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <tlhelp32.h>
#endif

ProcessLauncher::ProcessLauncher(QObject *parent) : QObject(parent)
{
}

void ProcessLauncher::runPowerShell(const QStringList &arguments, const QString &workingDir,
                                    int timeoutMs, Completion done, const QByteArray &input)
{
    auto *process = new QProcess(this);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    process->setWorkingDirectory(workingDir);
    connect(timer, &QTimer::timeout, process, [process]() {
        process->setProperty("timedOut", true);
        process->kill();
    });
    connect(process, &QProcess::started, process, [process, input]() {
        if (!input.isEmpty())
            process->write(input + '\n');
        process->closeWriteChannel();
    });
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
            [process, timer, done](int code, QProcess::ExitStatus status) {
        timer->stop();
        Result result;
        result.exitCode = code;
        result.normalExit = status == QProcess::NormalExit;
        result.timedOut = process->property("timedOut").toBool();
        result.output = process->readAllStandardOutput().trimmed();
        result.diagnostics = process->readAllStandardError().trimmed();
        process->deleteLater();
        done(result);
    });
    connect(process, &QProcess::errorOccurred, process, [process, timer, done](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        timer->stop();
        Result result;
        result.error = QStringLiteral("PowerShell 启动失败：") + process->errorString();
        process->deleteLater();
        done(result);
    });

    const QString powershell = QDir(qEnvironmentVariable("SystemRoot")).filePath(
        QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
    timer->start(timeoutMs);
    process->start(powershell, QStringList{
        QStringLiteral("-NoLogo"), QStringLiteral("-NoProfile"), QStringLiteral("-NonInteractive"),
        QStringLiteral("-ExecutionPolicy"), QStringLiteral("Bypass")} + arguments);
}

void ProcessLauncher::runCommand(const QString &command, const QString &workingDir, int timeoutMs,
                                 Completion done, const QString &target)
{
    const QString wrapped = QStringLiteral(
        "$ErrorActionPreference='Stop';"
        "$ProgressPreference='SilentlyContinue';"
        "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
        "$target=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String([Console]::In.ReadLine()));"
        "$workingDirectory=[Text.Encoding]::UTF8.GetString([Convert]::FromBase64String([Console]::In.ReadLine()));"
        "function Start-LiteralExe([string]$exe,[string]$directory){"
        "  $info=New-Object Diagnostics.ProcessStartInfo;"
        "  $info.FileName=$exe;"
        "  $info.WorkingDirectory=$directory;"
        "  $info.UseShellExecute=$true;"
        "  [Diagnostics.Process]::Start($info)"
        "};"
        "try {\n%1\n} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }").arg(command);
    QByteArray utf16le;
    utf16le.reserve(wrapped.size() * 2);
    for (QChar character : wrapped) {
        const ushort value = character.unicode();
        utf16le.append(char(value & 0xff));
        utf16le.append(char(value >> 8));
    }
    runPowerShell({QStringLiteral("-EncodedCommand"), QString::fromLatin1(utf16le.toBase64())},
                  workingDir, timeoutMs, done, target.toUtf8().toBase64() + '\n' +
                      QDir::toNativeSeparators(workingDir).toUtf8().toBase64());
}

OperationResult ProcessLauncher::launchResult(const Result &result, const QString &exe, const QString &name)
{
    const QString path = QDir::toNativeSeparators(exe);
    const QString output = QString::fromUtf8(result.output);
    if (result.normalExit && result.exitCode == 0 && output.startsWith(QStringLiteral("AUTOPY_STARTED ")))
        return {true, QStringLiteral("%1已启动（PID %2）。\n%3").arg(name, output.mid(15).trimmed(), path)};
    QString reason = result.error;
    if (result.timedOut)
        reason = QStringLiteral("等待进程启动结果超时。");
    else if (reason.isEmpty())
        reason = QStringLiteral("退出码 %1。\n%2").arg(result.exitCode).arg(
            result.diagnostics.isEmpty() ? output : QString::fromUtf8(result.diagnostics));
    return {false, QStringLiteral("%1启动失败。\n%2\n%3").arg(name, path, reason)};
}

namespace {
QString findRunningProcess(const QString &clientDir, const QStringList &knownExecutables,
                           QString *error, qint64 *processId, const QString &exactExecutable, bool knownOnly = false)
{
    if (processId)
        *processId = 0;
#ifdef Q_OS_WIN
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        *error = QStringLiteral("无法枚举客户端进程（Windows 错误 %1）。").arg(GetLastError());
        return {};
    }
    const QString prefix = QDir::cleanPath(QDir::fromNativeSeparators(clientDir)) + QLatin1Char('/');
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    QString found;
    if (!Process32FirstW(snapshot, &entry)) {
        *error = QStringLiteral("无法读取进程列表（Windows 错误 %1）。").arg(GetLastError());
        CloseHandle(snapshot);
        return {};
    }
    do {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        wchar_t buffer[32768];
        DWORD length = 32768;
        const bool resolved = process && QueryFullProcessImageNameW(process, 0, buffer, &length);
        if (process)
            CloseHandle(process);
        if (resolved) {
            const QString path = QDir::fromNativeSeparators(QString::fromWCharArray(buffer, int(length)));
            if (path.startsWith(prefix, Qt::CaseInsensitive) &&
                (exactExecutable.isEmpty() || path.compare(exactExecutable, Qt::CaseInsensitive) == 0) &&
                (!knownOnly || knownExecutables.contains(QFileInfo(path).fileName(), Qt::CaseInsensitive))) {
                found = path;
                if (processId)
                    *processId = entry.th32ProcessID;
                break;
            }
        } else if (knownExecutables.contains(QString::fromWCharArray(entry.szExeFile), Qt::CaseInsensitive)) {
            *error = QStringLiteral("无法确认同名客户端进程的路径（PID %1）。").arg(entry.th32ProcessID);
        }
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return found;
#else
    Q_UNUSED(clientDir)
    Q_UNUSED(knownExecutables)
    Q_UNUSED(error)
    Q_UNUSED(exactExecutable)
    Q_UNUSED(knownOnly)
    return {};
#endif
}
}

QString ProcessLauncher::runningClient(const QString &clientDir, const QStringList &knownExecutables,
                                       QString *error, qint64 *processId)
{
    return findRunningProcess(clientDir, knownExecutables, error, processId, {});
}

QString ProcessLauncher::runningExecutable(const QString &exe, QString *error)
{
    if (exe.isEmpty()) return {};
    const QFileInfo file(exe);
    return findRunningProcess(file.absolutePath(), {file.fileName()}, error, nullptr,
                              QDir::cleanPath(QDir::fromNativeSeparators(file.absoluteFilePath())));
}

QString ProcessLauncher::runningExecutable(const QString &directory, const QStringList &executables, QString *error)
{
    return findRunningProcess(directory, executables, error, nullptr, {}, true);
}
