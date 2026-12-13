#include "gamecontroller.h"
#include "OperationLogger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTextCodec>
#include <memory>

namespace {
QString decodeServerIdOutput(const QString &base64)
{
    const QByteArray bytes = QByteArray::fromBase64(base64.toLatin1());
    QTextCodec::ConverterState state;
    const QString utf8 = QTextCodec::codecForName("UTF-8")->toUnicode(bytes.constData(), bytes.size(), &state);
    // 原程序可能使用系统代码页，保留原始字节后再转换，避免中文输出损坏。
    return state.invalidChars || state.remainingChars ? QString::fromLocal8Bit(bytes) : utf8;
}
}

void GameController::registerServerId()
{
    if (busy() || m_serverIdBusy)
        return;
    m_serverIdInstall = {0, QStringLiteral("等待执行")};
    m_serverIdStart = {0, QStringLiteral("等待执行")};
    m_serverIdState = {0, QStringLiteral("等待执行")};
    m_serverIdTranscript.clear();
    m_serverIdBusy = true;
    setBusy(true);
    emit serverIdChanged();
    runServerIdStep(0);
}

void GameController::runServerIdStep(int step)
{
    State *state = step == 0 ? &m_serverIdInstall : step == 1 ? &m_serverIdStart : &m_serverIdState;
    state->status = 1;
    state->message = step == 0 ? QStringLiteral("正在以管理员权限安装服务…")
        : step == 1 ? QStringLiteral("正在以管理员权限启动服务…") : QStringLiteral("正在以管理员权限查询状态…");
    const QString serverDir = QDir(m_appDir).filePath(QStringLiteral("ServerID"));
    const QString exe = QDir::toNativeSeparators(QDir(serverDir).filePath(QStringLiteral("OLRegServer.exe")));
    const QString command = step == 0 ? QStringLiteral("/install")
        : step == 1 ? QStringLiteral("/start") : QStringLiteral("/state");
    m_serverIdTranscript += QStringLiteral("> \"%1\" %2\n工作目录: %3\n正在请求管理员权限并等待指令返回…\n")
        .arg(exe, command, QDir::toNativeSeparators(serverDir));
    emit serverIdChanged();
    if (!QFileInfo(exe).isFile()) {
        finishServerIdStep(step, -1, false, {}, QStringLiteral("找不到文件：") + exe);
        return;
    }

    QFile source(QStringLiteral(":/scripts/Invoke-ServerIdCommand.ps1"));
    const auto temporary = std::make_shared<QTemporaryDir>(
        QDir::temp().filePath(QStringLiteral("AutoPy-ServerId-XXXXXX")));
    const QString scriptPath = temporary->filePath(QStringLiteral("Invoke-ServerIdCommand.ps1"));
    const QString resultPath = temporary->filePath(QStringLiteral("result.json"));
    QString error;
    if (!temporary->isValid() || !source.open(QIODevice::ReadOnly) ||
        !FileOperations::write(scriptPath, QByteArray::fromHex("efbbbf") + source.readAll(), &error)) {
        finishServerIdStep(step, -1, false, {}, QStringLiteral("无法准备管理员执行脚本。") + error);
        return;
    }
    m_serverIdLauncher.runPowerShell({QStringLiteral("-File"), scriptPath,
        QStringLiteral("-ServerPath"), exe, QStringLiteral("-Command"), command,
        QStringLiteral("-ResultPath"), resultPath}, serverDir, 120000,
        [this, temporary, resultPath, step, exe, command](const ProcessLauncher::Result &process) {
        QFile resultFile(resultPath);
        const QJsonObject result = resultFile.open(QIODevice::ReadOnly)
            ? QJsonDocument::fromJson(resultFile.readAll()).object() : QJsonObject();
        const bool elevated = result.value(QStringLiteral("elevated")).toBool();
        const bool executed = process.normalExit && process.exitCode == 0 && !process.timedOut &&
            elevated && (result.value(QStringLiteral("started")).toBool() ||
                         result.value(QStringLiteral("skipped")).toBool()) &&
            result.value(QStringLiteral("command")).toString() == command &&
            result.value(QStringLiteral("executable")).toString() == exe &&
            result.value(QStringLiteral("failureReason")).toString().isEmpty();
        QString output = decodeServerIdOutput(result.value(QStringLiteral("outputBase64")).toString());
        QString diagnostics = decodeServerIdOutput(result.value(QStringLiteral("errorBase64")).toString());
        QString failure = result.value(QStringLiteral("failureReason")).toString();
        if (process.timedOut)
            failure = QStringLiteral("等待管理员执行结果超时，请检查 UAC 提示或当前指令。");
        else if (!process.error.isEmpty())
            failure = process.error;
        else if (!executed && failure.isEmpty())
            failure = QStringLiteral("未收到有效的管理员执行结果。\n") + QString::fromLocal8Bit(process.diagnostics);
        if (!failure.isEmpty())
            diagnostics += (diagnostics.isEmpty() ? QString() : QStringLiteral("\n")) + failure;
        m_serverIdTranscript += QStringLiteral("管理员权限: %1\n")
            .arg(elevated ? QStringLiteral("是") : QStringLiteral("未取得"));
        const bool skipped = result.value(QStringLiteral("skipped")).toBool();
        if (skipped)
            m_serverIdTranscript += QStringLiteral("执行说明: 服务状态已满足要求，本步未重复调用程序。\n");
        finishServerIdStep(step, result.value(QStringLiteral("exitCode")).toInt(-1), executed, output, diagnostics, skipped);
    });
}

void GameController::finishServerIdStep(int step, int exitCode, bool executed,
                                      const QString &standardOutput, const QString &standardError, bool skipped)
{
    if (step < 0 || step > 2)
        return;
    State *state = step == 0 ? &m_serverIdInstall : step == 1 ? &m_serverIdStart : &m_serverIdState;
    const QString text = (standardOutput + QLatin1Char('\n') + standardError).trimmed();
    // /state 用退出码返回状态枚举，真实 Running 为 4，必须按返回内容判断。
    const bool success = executed && (step == 2
        ? text.contains(QStringLiteral("State=Running"), Qt::CaseInsensitive) : exitCode == 0);
    state->status = success ? 2 : 3;
    state->message = success ? (skipped ? (step == 0 ? QStringLiteral("已安装，跳过重复安装") : QStringLiteral("已运行，跳过重复启动"))
        : step == 2 ? QStringLiteral("执行成功：返回内容包含 State=Running") : QStringLiteral("管理员执行成功，返回内容见执行明细"))
        : QStringLiteral("执行失败：") + (text.isEmpty() ? QStringLiteral("退出码 %1").arg(exitCode) : text);
    m_serverIdTranscript += QStringLiteral("退出码: %1\n标准输出:\n%2\n错误输出:\n%3\n结果: %4\n\n")
        .arg(skipped ? QStringLiteral("未执行（无需重复操作）") : QString::number(exitCode))
        .arg(standardOutput.isEmpty() ? QStringLiteral("（无输出）") : standardOutput,
                          standardError.isEmpty() ? QStringLiteral("（无输出）") : standardError, state->message);
    OperationLogger(m_appDir, QStringLiteral("serverid")).write(
        success ? QStringLiteral("成功") : QStringLiteral("失败"), m_serverIdTranscript);
    emit serverIdChanged();
    if (success && step < 2) {
        runServerIdStep(step + 1);
    } else {
        m_serverIdBusy = false;
        setBusy(false);
        emit serverIdChanged();
    }
}
