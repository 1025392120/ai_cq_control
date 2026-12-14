#include "LaunchToolsManager.h"
#include "PatchScanner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {
#ifdef Q_OS_WIN
HWND editorWindow(qint64 processId)
{
    struct Search { DWORD processId; HWND window; } search{DWORD(processId), nullptr};
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        auto *search = reinterpret_cast<Search *>(parameter);
        DWORD processId = 0;
        GetWindowThreadProcessId(window, &processId);
        if (processId == search->processId && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) {
            search->window = window;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.window;
}
#endif
}

LaunchToolsManager::LaunchToolsManager(const QString &appDir, QObject *parent)
    : QObject(parent), m_appDir(appDir)
{
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &LaunchToolsManager::pollEditors);
}

LaunchToolsManager::~LaunchToolsManager()
{
    m_timer.stop();
    // 编辑器独立运行，退出 AutoPy 时只释放句柄，不丢弃尚未保存的编辑内容。
    release(m_item);
    release(m_monster);
    for (auto *process : m_launcher.findChildren<QProcess *>()) {
        process->disconnect();
        if (process->state() != QProcess::NotRunning) {
            process->kill();
            process->waitForFinished(3000);
        }
    }
}

void LaunchToolsManager::updateStatus(int status, const QString &message)
{
    m_status = status;
    m_message = message;
    emit statusChanged();
}

void LaunchToolsManager::startGmAssistant()
{
    if (busy()) return;
    const QString executable = QDir(m_appDir).filePath(QStringLiteral("cqbb/GMV17.exe"));
    if (!QFileInfo(executable).isFile()) {
        updateStatus(3, QStringLiteral("找不到 GM充值助手：%1").arg(QDir::toNativeSeparators(executable)));
        emit noticeRequested(QStringLiteral("GM充值助手"), m_message);
        return;
    }
    // 沿用现有启动器的精确路径检查，兼容手动打开助手后的重复点击。
    const QString command = QStringLiteral(R"PS(
        $target=[IO.Path]::GetFullPath($target)
        foreach($process in [Diagnostics.Process]::GetProcessesByName([IO.Path]::GetFileNameWithoutExtension($target))) {
            $item=Get-CimInstance Win32_Process -Filter ('ProcessId = ' + $process.Id)
            if($item -and !$item.ExecutablePath){throw 'Unable to verify the assistant executable path'}
            if($item.ExecutablePath -and [string]::Equals([IO.Path]::GetFullPath($item.ExecutablePath),$target,[StringComparison]::OrdinalIgnoreCase)) {
                Write-Output 'AUTOPY_ALREADY_RUNNING'; return
            }
        }
        $process=Start-LiteralExe $target $workingDirectory
        Start-Sleep -Seconds 2
        $process.Refresh()
        if($process.HasExited){throw ('Assistant exited immediately, exit code: '+$process.ExitCode)}
        Write-Output ('AUTOPY_STARTED '+$process.Id)
    )PS");
    m_gmBusy = true;
    emit busyChanged();
    updateStatus(1, QStringLiteral("正在打开 GM充值助手…"));
    m_launcher.runCommand(command, QFileInfo(executable).absolutePath(), 45000,
        [this, executable](const ProcessLauncher::Result &process) {
            const bool alreadyOpen = process.normalExit && process.exitCode == 0 && process.output.trimmed() == "AUTOPY_ALREADY_RUNNING";
            const OperationResult result = alreadyOpen ? OperationResult{true, QStringLiteral("已经打开了GM充值助手。")}
                : ProcessLauncher::launchResult(process, executable, QStringLiteral("GM充值助手"));
            m_gmBusy = false;
            updateStatus(result.success ? 2 : 3, result.message);
            emit busyChanged();
            if (!result.success)
                emit noticeRequested(QStringLiteral("GM充值助手"), result.message);
        }, QDir::toNativeSeparators(executable));
}

void LaunchToolsManager::release(Editor &editor)
{
#ifdef Q_OS_WIN
    if (editor.processHandle) CloseHandle(reinterpret_cast<HANDLE>(editor.processHandle));
#endif
    editor = {};
}

void LaunchToolsManager::toggleItemFilter(const QString &versionRoot)
{
    toggle(m_item, versionRoot, QStringLiteral("物品过滤.txt"), Operation::OpenItem, Operation::CloseItem);
}

void LaunchToolsManager::toggleMonsterFilter(const QString &versionRoot)
{
    toggle(m_monster, versionRoot, QStringLiteral("怪物过滤.txt"), Operation::OpenMonster, Operation::CloseMonster);
}

void LaunchToolsManager::toggle(Editor &editor, const QString &versionRoot, const QString &name,
                                Operation opening, Operation closing)
{
    if (busy()) return;
    QString error;
    if (editor.processHandle) {
        if (!requestClose(editor, &error)) { updateStatus(3, error); return; }
        m_operation = closing;
    } else {
        if (versionRoot.isEmpty()) { updateStatus(3, QStringLiteral("请先选择版本。")); return; }
        const QString path = QDir(versionRoot).filePath(name);
        if (!PatchScanner::safeTarget(versionRoot, name, &error) || !QFileInfo(path).isFile()) {
            updateStatus(3, QStringLiteral("找不到可用的过滤文件：%1\n%2").arg(QDir::toNativeSeparators(path), error));
            return;
        }
        QFile readable(path);
        if (!readable.open(QIODevice::ReadOnly)) {
            updateStatus(3, QStringLiteral("无法读取过滤文件：%1\n%2").arg(QDir::toNativeSeparators(path), readable.errorString()));
            return;
        }
        readable.close();
#ifdef Q_OS_WIN
        const QString notepad = QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/notepad.exe"));
        qint64 processId = 0;
        if (!QProcess::startDetached(notepad, {QDir::toNativeSeparators(path)}, versionRoot, &processId)) {
            updateStatus(3, QStringLiteral("无法打开过滤文件：%1").arg(QDir::toNativeSeparators(path)));
            return;
        }
        const HANDLE process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(processId));
        if (!process) { updateStatus(3, QStringLiteral("无法确认过滤文件编辑器进程，请检查运行权限。")); return; }
        wchar_t image[32768];
        DWORD length = 32768;
        if (!QueryFullProcessImageNameW(process, 0, image, &length) ||
            QDir::fromNativeSeparators(QString::fromWCharArray(image, int(length))).compare(
                QDir::fromNativeSeparators(notepad), Qt::CaseInsensitive) != 0) {
            CloseHandle(process);
            updateStatus(3, QStringLiteral("记事本未创建可独立管理的编辑器进程，无法确认过滤文件已打开。"));
            return;
        }
        editor.processHandle = reinterpret_cast<quintptr>(process);
        editor.processId = processId;
        editor.path = path;
        m_operation = opening;
#else
        updateStatus(3, QStringLiteral("过滤文件编辑器需要 Windows。"));
        return;
#endif
    }
    m_clock.start();
    m_timer.start();
    updateStatus(1, QStringLiteral("正在%1%2…").arg(editor.opened ? QStringLiteral("关闭") : QStringLiteral("打开"), name));
    emit busyChanged();
}

bool LaunchToolsManager::requestClose(Editor &editor, QString *error)
{
#ifdef Q_OS_WIN
    if (!editor.processHandle || WaitForSingleObject(reinterpret_cast<HANDLE>(editor.processHandle), 0) == WAIT_OBJECT_0)
        return true;
    HWND window = reinterpret_cast<HWND>(editor.window);
    DWORD processId = 0;
    if (window) GetWindowThreadProcessId(window, &processId);
    if (!window || processId != DWORD(editor.processId)) window = editorWindow(editor.processId);
    // 只向本次打开的编辑器发送正常关闭请求，由记事本处理未保存内容。
    if (window && PostMessageW(window, WM_CLOSE, 0, 0)) return true;
#endif
    *error = QStringLiteral("无法关闭对应的过滤文件编辑器，请先处理编辑器中的提示。");
    return false;
}

void LaunchToolsManager::closeFilters(std::function<void(const OperationResult &)> done)
{
    if (busy()) { done({false, QStringLiteral("过滤文件正在操作中，请稍后重试。")}); return; }
    QString error;
    if (!requestClose(m_item, &error) || !requestClose(m_monster, &error)) {
        updateStatus(3, error);
        done({false, error});
        return;
    }
    m_completion = std::move(done);
    m_operation = Operation::CloseAll;
    m_clock.start();
    m_timer.start();
    updateStatus(1, QStringLiteral("正在关闭当前版本的过滤文件…"));
    emit busyChanged();
    pollEditors();
}

void LaunchToolsManager::finish(const OperationResult &result)
{
    m_operation = Operation::None;
    updateStatus(result.success ? 2 : 3, result.message);
    emit busyChanged();
    auto completion = std::move(m_completion);
    m_completion = {};
    if (completion) completion(result);
}

void LaunchToolsManager::pollEditors()
{
#ifdef Q_OS_WIN
    bool changed = false;
    QStringList closedFiles;
    for (Editor *editor : {&m_item, &m_monster}) {
        if (!editor->processHandle) continue;
        if (WaitForSingleObject(reinterpret_cast<HANDLE>(editor->processHandle), 0) == WAIT_OBJECT_0) {
            closedFiles.append(QFileInfo(editor->path).fileName());
            release(*editor);
            changed = true;
        } else if (!editor->opened && m_operation == Operation::None) {
            if (const HWND window = editorWindow(editor->processId)) {
                editor->window = reinterpret_cast<quintptr>(window);
                editor->opened = true;
                changed = true;
            }
        }
    }
    if (changed) emit filterStateChanged();
    if (!closedFiles.isEmpty() && m_operation == Operation::None && !m_gmBusy)
        updateStatus(2, closedFiles.join(QStringLiteral("、")) + QStringLiteral("已关闭。"));
    if (m_operation == Operation::OpenItem || m_operation == Operation::OpenMonster) {
        Editor &editor = m_operation == Operation::OpenItem ? m_item : m_monster;
        if (!editor.processHandle) {
            finish({false, QStringLiteral("过滤文件编辑器已退出，文件未打开。")});
        } else if (const HWND window = editorWindow(editor.processId)) {
            editor.window = reinterpret_cast<quintptr>(window);
            editor.opened = true;
            emit filterStateChanged();
            finish({true, QStringLiteral("已打开%1").arg(QFileInfo(editor.path).fileName())});
        } else if (m_clock.elapsed() >= 10000) {
            finish({false, QStringLiteral("等待过滤文件编辑器窗口超时，请检查记事本。")});
        }
    } else if (m_operation != Operation::None) {
        const bool closed = m_operation == Operation::CloseAll ? !hasOpenFilters()
            : m_operation == Operation::CloseItem ? !m_item.processHandle : !m_monster.processHandle;
        if (closed) {
            finish({true, QStringLiteral("过滤文件已关闭。")});
        } else if (m_clock.elapsed() >= 10000) {
            finish({false, QStringLiteral("过滤文件仍未关闭，请处理记事本的保存提示后重试。")});
        }
    }
    if (!hasOpenFilters() && m_operation == Operation::None) m_timer.stop();
#endif
}
