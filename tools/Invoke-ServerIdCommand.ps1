param(
    [Parameter(Mandatory = $true)][string]$ServerPath,
    [Parameter(Mandatory = $true)][ValidateSet('/install', '/start', '/state')][string]$Command,
    [Parameter(Mandatory = $true)][string]$ResultPath,
    [switch]$Elevated
)

$ErrorActionPreference = 'Stop'
$result = [ordered]@{
    command = $Command
    executable = $ServerPath
    elevated = $false
    started = $false
    skipped = $false
    exitCode = -1
    outputBase64 = ''
    errorBase64 = ''
    failureReason = ''
}

function Save-Result {
    [IO.File]::WriteAllText($ResultPath, ($result | ConvertTo-Json -Compress),
                          [Text.UTF8Encoding]::new($false))
}

try {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    $result.elevated = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    if (!$result.elevated) {
        if ($Elevated) { throw '未获得管理员权限，指令未执行。' }
        # RunAs 无法重定向输出，由管理员进程采集原始字节并通过结果文件返回。
        $arguments = @($PSCommandPath, $ServerPath, $Command, $ResultPath) | ForEach-Object {
            "'" + $_.Replace("'", "''") + "'"
        }
        $script = '& ' + $arguments[0] + ' -ServerPath ' + $arguments[1] +
                  ' -Command ' + $arguments[2] + ' -ResultPath ' + $arguments[3] + ' -Elevated'
        $encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($script))
        $broker = Start-Process -FilePath "$PSHOME\powershell.exe" -Verb RunAs -WindowStyle Hidden `
            -ArgumentList @('-NoLogo', '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
                            '-EncodedCommand', $encoded) -PassThru
        $broker.WaitForExit()
        if (!(Test-Path -LiteralPath $ResultPath -PathType Leaf)) {
            throw "管理员进程未返回执行结果，退出码：$($broker.ExitCode)。"
        }
        exit 0
    }

    # 已安装且指向同一程序时，不再次触发原程序的重复安装异常或重复启动。
    $serviceKey = 'Registry::HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Services\OLRegServer'
    $registeredPath = if (Test-Path -LiteralPath $serviceKey) {
        [Environment]::ExpandEnvironmentVariables((Get-ItemProperty -LiteralPath $serviceKey).ImagePath).Trim('"')
    } else { '' }
    $sameProgram = [string]::Equals($registeredPath, $ServerPath, [StringComparison]::OrdinalIgnoreCase)
    $skipReason = ''
    if ($sameProgram -and $Command -eq '/install') {
        $skipReason = '服务已安装且程序路径一致，本步跳过重复执行 /install。'
    } elseif ($sameProgram -and $Command -eq '/start' -and (Get-Service -Name OLRegServer).Status -eq 'Running') {
        $skipReason = '服务已运行且程序路径一致，本步跳过重复执行 /start。'
    }
    if ($skipReason) {
        $result.skipped = $true
        $result.exitCode = 0
        $result.outputBase64 = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($skipReason))
        Save-Result
        exit 0
    }

    $info = New-Object Diagnostics.ProcessStartInfo
    $info.FileName = $ServerPath
    $info.Arguments = $Command
    $info.WorkingDirectory = [IO.Path]::GetDirectoryName($ServerPath)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.RedirectStandardInput = $true
    $process = New-Object Diagnostics.Process
    $process.StartInfo = $info
    $stdout = New-Object IO.MemoryStream
    $stderr = New-Object IO.MemoryStream
    try {
        [void]$process.Start()
        $result.started = $true
        $process.StandardInput.Close()
        # 同时读取两个输出流，避免缓冲区写满导致命令等待。
        $readOutput = $process.StandardOutput.BaseStream.CopyToAsync($stdout)
        $readError = $process.StandardError.BaseStream.CopyToAsync($stderr)
        $timedOut = !$process.WaitForExit(30000)
        if ($timedOut) {
            $process.Kill()
            $process.WaitForExit()
        }
        $readOutput.Wait()
        $readError.Wait()
        $result.exitCode = $process.ExitCode
        $result.outputBase64 = [Convert]::ToBase64String($stdout.ToArray())
        $result.errorBase64 = [Convert]::ToBase64String($stderr.ToArray())
        if ($timedOut) { throw '指令执行超过 30 秒，已终止本条指令，后续步骤未执行。' }
    } finally {
        $process.Dispose()
        $stdout.Dispose()
        $stderr.Dispose()
    }
} catch {
    $result.failureReason = $_.Exception.Message
}

Save-Result
