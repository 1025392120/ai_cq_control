#include "ProcessShutdown.h"

#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSet>
#include <QThread>
#include <QVector>
#include <memory>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <tlhelp32.h>

namespace {
using ProcessHandle = std::shared_ptr<void>;

ProcessHandle handle(HANDLE value)
{
    return ProcessHandle(value, [](HANDLE item) { if (item && item != INVALID_HANDLE_VALUE) CloseHandle(item); });
}

bool exited(HANDLE process)
{
    return WaitForSingleObject(process, 0) == WAIT_OBJECT_0;
}

QString imagePath(HANDLE process)
{
    wchar_t buffer[32768];
    DWORD length = 32768;
    if (!QueryFullProcessImageNameW(process, 0, buffer, &length)) return {};
    return QDir::cleanPath(QDir::fromNativeSeparators(QString::fromWCharArray(buffer, int(length))));
}

QString failure(const QString &action, DWORD pid, DWORD code, const QString &target)
{
    return QStringLiteral("关闭失败：%1（PID %2，Windows 错误 %3）。\n%4").arg(action).arg(pid).arg(code)
        .arg(QDir::toNativeSeparators(target));
}

struct TargetProcess {
    DWORD pid;
    QString path;
    ProcessHandle process;
};

bool collect(const QString &target, bool directory, const QSet<QString> &knownNames,
             QVector<TargetProcess> *targets, QString *error)
{
    const auto snapshot = handle(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (snapshot.get() == INVALID_HANDLE_VALUE) {
        *error = failure(QStringLiteral("无法枚举进程"), 0, GetLastError(), target);
        return false;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!Process32FirstW(snapshot.get(), &entry)) {
        *error = failure(QStringLiteral("无法读取进程列表"), 0, GetLastError(), target);
        return false;
    }
    const QString prefix = target + QLatin1Char('/');
    do {
        const DWORD pid = entry.th32ProcessID;
        if (!pid) continue;
        const bool known = knownNames.contains(QString::fromWCharArray(entry.szExeFile).toCaseFolded());
        const auto query = handle(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
        if (!query) {
            const DWORD code = GetLastError();
            if (known && code != ERROR_INVALID_PARAMETER) {
                *error = failure(QStringLiteral("无法确认同名进程身份，请检查运行权限"), pid, code, target);
                return false;
            }
            continue;
        }
        if (exited(query.get())) continue;
        const QString path = imagePath(query.get());
        if (path.isEmpty()) {
            const DWORD code = GetLastError();
            if (known && !exited(query.get())) {
                *error = failure(QStringLiteral("无法读取活进程路径"), pid, code, target);
                return false;
            }
            continue;
        }
        if (directory ? !path.startsWith(prefix, Qt::CaseInsensitive) : path.compare(target, Qt::CaseInsensitive) != 0)
            continue;
        const auto process = handle(OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
        if (!process) {
            const DWORD code = GetLastError();
            if (exited(query.get()) || code == ERROR_INVALID_PARAMETER) continue;
            *error = failure(QStringLiteral("无法获得关闭进程的权限"), pid, code, path);
            return false;
        }
        if (exited(process.get())) continue;
        // 校验和终止均使用同一个句柄，避免进程退出或 PID 复用后处理错误目标。
        if (imagePath(process.get()).compare(path, Qt::CaseInsensitive) != 0) {
            if (exited(process.get())) continue;
            *error = failure(QStringLiteral("关闭前进程身份发生变化"), pid, 0, path);
            return false;
        }
        targets->append({pid, path, process});
    } while (Process32NextW(snapshot.get(), &entry));
    return true;
}
}
#endif

OperationResult ProcessShutdown::stop(const QString &target, bool directory)
{
    if (!QDir::isAbsolutePath(target) || (directory && QDir(target).isRoot()))
        return {false, QStringLiteral("关闭失败：无效的进程目标路径。")};
#ifdef Q_OS_WIN
    const QString normalized = QDir::cleanPath(QDir::fromNativeSeparators(target));
    QSet<QString> knownNames;
    if (directory) {
        knownNames.insert(QStringLiteral("bluem2_client.dat"));
        QDirIterator files(normalized, {QStringLiteral("*.exe")}, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
        while (files.hasNext()) { files.next(); knownNames.insert(files.fileInfo().fileName().toCaseFolded()); }
    } else knownNames.insert(QFileInfo(normalized).fileName().toCaseFolded());
    QElapsedTimer clock;
    clock.start();
    do {
        QVector<TargetProcess> targets;
        QString error;
        if (!collect(normalized, directory, knownNames, &targets, &error)) return {false, error};
        if (targets.isEmpty()) return {true, QStringLiteral("已关闭（未运行时无需重复关闭）。")};
        QVector<TargetProcess> pendingClientExits;
        for (const auto &item : targets) {
            if (exited(item.process.get())) continue;
            if (!TerminateProcess(item.process.get(), 0)) {
                const DWORD code = GetLastError();
                if (exited(item.process.get())) continue;
                // Only the BLUE client in directory shutdown can defer error 5.
                // Finish closing its matched companion processes before waiting
                // on the original, already validated handle. Never ignore error 5.
                if (directory && code == ERROR_ACCESS_DENIED &&
                    QFileInfo(item.path).fileName().compare(QStringLiteral("bluem2_client.dat"), Qt::CaseInsensitive) == 0) {
                    pendingClientExits.append(item);
                    continue;
                }
                return {false, failure(QStringLiteral("终止进程失败"), item.pid, code, item.path)};
            }
            const DWORD remaining = DWORD(qMax<qint64>(0, 12000 - clock.elapsed()));
            if (WaitForSingleObject(item.process.get(), remaining) != WAIT_OBJECT_0)
                return {false, failure(QStringLiteral("等待进程退出超时"), item.pid, WAIT_TIMEOUT, item.path)};
        }
        for (const auto &item : pendingClientExits) {
            const DWORD remaining = DWORD(qMax<qint64>(0, 12000 - clock.elapsed()));
            const DWORD waitResult = WaitForSingleObject(item.process.get(), remaining);
            if (waitResult == WAIT_OBJECT_0) continue;
            if (waitResult == WAIT_FAILED) {
                const DWORD code = GetLastError();
                return {false, failure(QStringLiteral("无法确认进程已退出"), item.pid, code, item.path)};
            }
            return {false, failure(QStringLiteral("终止进程失败"), item.pid, ERROR_ACCESS_DENIED, item.path)};
        }
        // If a deferred exit consumed the remaining time, still verify the
        // entire target directory once before reporting a timeout.
        if (!pendingClientExits.isEmpty() && clock.elapsed() >= 11950) {
            QVector<TargetProcess> remainingTargets;
            if (!collect(normalized, directory, knownNames, &remainingTargets, &error)) return {false, error};
            if (remainingTargets.isEmpty()) return {true, QStringLiteral("已关闭（未运行时无需重复关闭）。")};
        }
        QThread::msleep(50);
    } while (clock.elapsed() < 12000);
    return {false, QStringLiteral("关闭失败：等待目标路径中的进程退出超时。\n%1").arg(QDir::toNativeSeparators(target))};
#else
    return {false, QStringLiteral("关闭进程需要 Windows。")};
#endif
}
