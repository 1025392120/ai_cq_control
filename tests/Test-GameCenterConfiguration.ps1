#requires -Version 5.1
param([string]$IntegrationExecutable, [string]$ConfigurationScript, [Alias('Modes')][string[]]$RequestedModes, [switch]$ActivationOnly)
$ErrorActionPreference = 'Stop'
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('AutoPy-config-fixture-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testRoot
$scriptPath = Join-Path $PSScriptRoot '..\tools\Configure-BlueGameCenter.ps1'
if ($ConfigurationScript) { $scriptPath = $ConfigurationScript }
$binary = Join-Path $testRoot 'GameCenter.exe'
Add-Type -Path (Join-Path $PSScriptRoot 'GameCenterConfigurationFixture.cs') -ReferencedAssemblies System.Windows.Forms,System.Drawing -OutputAssembly $binary -OutputType WindowsApplication
$failures = 0
if ($ActivationOnly) {
    $controlScript=Join-Path $PSScriptRoot '..\tools\Control-BlueGameCenter.ps1'
    $cases=@('default','first','second','failed','invalid','no-prompt','unrelated')
    $cases += @('gateway-only','gateway-first','gateway-simultaneous','gateway-late','gateway-m2-second',
        'gateway-failed','gateway-invalid','gateway-default','gateway-no-prompt')
    if ($IntegrationExecutable) { $cases += @('wrapper-success','wrapper-failed','wrapper-gateway-success','wrapper-gateway-failed') }
    if ($RequestedModes) { $cases=@($cases | Where-Object { $_ -in ($RequestedModes -split ',') }) }
    foreach ($case in $cases) {
        $caseRoot=Join-Path $testRoot ($case+' space [literal]')
        $serverRoot=Join-Path $caseRoot 'MirServer'
        $engineRoot=Join-Path $serverRoot 'Mir200'
        [void][IO.Directory]::CreateDirectory($engineRoot)
        [void][IO.Directory]::CreateDirectory((Join-Path $caseRoot 'cqbb'))
        $controllerExe=Join-Path $serverRoot 'GameCenter.exe'
        Copy-Item -LiteralPath $binary -Destination $controllerExe
        Copy-Item -LiteralPath $binary -Destination (Join-Path $engineRoot 'M2Server.exe')
        [IO.File]::WriteAllText((Join-Path $serverRoot 'Config.ini'),"[GameConf]`r`nGameDirectory=$serverRoot\`r`n",[Text.Encoding]::ASCII)
        $mode=switch ($case) {
            'no-prompt' { 'success' }
            'unrelated' { 'activation-unrelated' }
            'failed' { 'activation-failed' }
            'wrapper-failed' { 'activation-failed' }
            'wrapper-gateway-success' { 'gateway-only' }
            'wrapper-gateway-failed' { 'gateway-failed' }
            'gateway-default' { 'gateway-only' }
            { $_.StartsWith('gateway-') } { $_ }
            default { 'activation-first' }
        }
        $gatewayCase=$mode.StartsWith('gateway-')
        if ($gatewayCase) {
            [void][IO.Directory]::CreateDirectory((Join-Path $serverRoot 'RunGate'))
            Copy-Item -LiteralPath $binary -Destination (Join-Path $serverRoot 'RunGate\RunGate.exe')
            [IO.File]::AppendAllText((Join-Path $serverRoot 'Config.ini'),"[RunGate]`r`nCount=1`r`n")
            $gatewayCode=if ($case -eq 'gateway-default') { 'SFCZB-AAX3C-A8UN5-SHL63' } else { 'custom-gateway' }
            [IO.File]::WriteAllText((Join-Path $serverRoot 'accepted-gateway-code.txt'),$gatewayCode)
        }
        [IO.File]::WriteAllText((Join-Path $serverRoot 'fixture-mode.txt'),$mode)
        $accepted=if ($case -eq 'default') { 'XR9ZT-666Z8-JF3QR-RHKY5' } elseif ($case -in @('second','gateway-m2-second')) { 'custom-second' } else { 'custom-first' }
        [IO.File]::WriteAllText((Join-Path $serverRoot 'accepted-code.txt'),$accepted)
        $configuration=Join-Path $caseRoot 'cqbb\server_activation.json'
        if ($case -in @('invalid','no-prompt')) { [IO.File]::WriteAllText($configuration,'{invalid JSON') }
        elseif ($case -ne 'default') {
            $settings=@{schemaVersion=1;activationCodes=@('custom-first','custom-second'); preserveSetting='retained'}
            if ($gatewayCase -and $case -ne 'gateway-default') { $settings.gatewayActivationCode=if ($case -eq 'gateway-invalid') { '' } else { 'custom-gateway' } }
            [IO.File]::WriteAllText($configuration,($settings | ConvertTo-Json))
        }
        $decoy=$null
        $gatewayDecoy=$null
        try {
            if ($case -eq 'no-prompt') {
                $otherRoot=Join-Path $caseRoot 'OtherVersion\MirServer'
                [void][IO.Directory]::CreateDirectory((Join-Path $otherRoot 'Mir200'))
                Copy-Item -LiteralPath $binary -Destination (Join-Path $otherRoot 'Mir200\M2Server.exe')
                [IO.File]::WriteAllText((Join-Path $otherRoot 'fixture-mode.txt'),'activation-first')
                [IO.File]::WriteAllText((Join-Path $otherRoot 'accepted-code.txt'),'custom-first')
                $decoyInfo=New-Object Diagnostics.ProcessStartInfo
                $decoyInfo.FileName=Join-Path $otherRoot 'Mir200\M2Server.exe'
                $decoy=[Diagnostics.Process]::Start($decoyInfo)
                [void][IO.Directory]::CreateDirectory((Join-Path $otherRoot 'RunGate'))
                Copy-Item -LiteralPath $binary -Destination (Join-Path $otherRoot 'RunGate\RunGate.exe')
                [IO.File]::WriteAllText((Join-Path $otherRoot 'accepted-gateway-code.txt'),'custom-gateway')
                $gatewayInfo=New-Object Diagnostics.ProcessStartInfo
                $gatewayInfo.FileName=Join-Path $otherRoot 'RunGate\RunGate.exe'
                $gatewayDecoy=[Diagnostics.Process]::Start($gatewayInfo)
            }
            $expected=$case -in @('default','first','second','no-prompt','wrapper-success','wrapper-gateway-success') -or
                ($gatewayCase -and $case -notin @('gateway-failed','gateway-invalid','wrapper-gateway-failed'))
            if ($case.StartsWith('wrapper-')) {
                $runner=Join-Path $caseRoot 'AutoPyIntegration.exe'
                Copy-Item -LiteralPath $IntegrationExecutable -Destination $runner
                $output=& $runner --activation-wrapper $controllerExe ([int]$expected)
                $ok=$LASTEXITCODE -eq 0
                Write-Output ("activation {0}: {1}" -f $case,$ok)
            } else {
                $output=& powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $controlScript -GameCenterPath $controllerExe -Action 1 -ActivationConfigPath $configuration -TimeoutSeconds 18
                $exitCode=$LASTEXITCODE
                $result=$output | ConvertFrom-Json
                $expectedAttempts=switch ($case) {
                    'default' {1}; 'first' {1}; 'second' {2}; 'failed' {2}
                    'gateway-first' {1}; 'gateway-simultaneous' {1}; 'gateway-late' {1}; 'gateway-m2-second' {2}; default {0}
                }
                $ok=$result.success -eq $expected -and (($exitCode -eq 0) -eq $expected) -and $result.activationAttempts -eq $expectedAttempts
                $expectedGatewayAttempts=if ($gatewayCase -and $case -notin @('gateway-invalid','gateway-no-prompt')) {1} else {0}
                $ok=$ok -and $result.gatewayActivationAttempts -eq $expectedGatewayAttempts
                if ($case -in @('gateway-failed','gateway-invalid')) { $ok=$ok -and $result.verification -eq 'gateway_activation_failed' }
                if ($case -in @('gateway-first','gateway-simultaneous','gateway-m2-second','gateway-late')) {
                    $order=[IO.File]::ReadAllLines((Join-Path $serverRoot 'activation-order.txt'))
                    $first=if ($case -eq 'gateway-late') {'engine'} else {'gateway'}
                    $ok=$ok -and $order[0] -eq $first -and $order.Count -eq (1+$expectedAttempts)
                }
                if ($case -eq 'gateway-default') {
                    $saved=[IO.File]::ReadAllText($configuration) | ConvertFrom-Json
                    $ok=$ok -and $saved.gatewayActivationCode -eq 'SFCZB-AAX3C-A8UN5-SHL63' -and
                        $saved.activationCodes[0] -eq 'custom-first' -and $saved.activationCodes[1] -eq 'custom-second' -and $saved.preserveSetting -eq 'retained'
                }
                if ($case -in @('failed','invalid')) { $ok=$ok -and $result.verification -eq 'activation_failed' }
                if ($case -in @('no-prompt','unrelated')) { $ok=$ok -and -not $result.activationDetected }
                if ($decoy) { $ok=$ok -and -not $decoy.HasExited -and -not [IO.File]::Exists((Join-Path $otherRoot 'activation-trace.txt')) }
                if ($gatewayDecoy) { $ok=$ok -and -not $gatewayDecoy.HasExited -and -not [IO.File]::Exists((Join-Path $otherRoot 'activation-order.txt')) }
                if ($case -eq 'default') {
                    $created=[IO.File]::ReadAllText($configuration) | ConvertFrom-Json
                    $ok=$ok -and $created.activationCodes[0] -eq 'XR9ZT-666Z8-JF3QR-RHKY5' -and $created.activationCodes[1] -eq 'RDY64-5XXM8-J7THW-MMVUT'
                }
                Write-Output ("activation {0}: {1}; exit={2}; attempts={3}; gatewayAttempts={4}; verification={5}" -f $case,$ok,$exitCode,$result.activationAttempts,$result.gatewayActivationAttempts,$result.verification)
            }
            if (-not $ok) { ++$failures }
        } finally {
            # 只回收当前用例目录内的替身进程，保留真实服务端及其他版本。
            foreach ($name in @('GameCenter','M2Server','RunGate')) {
                foreach ($process in [Diagnostics.Process]::GetProcessesByName($name)) {
                    if ($process.HasExited) { continue }
                    if ($process.MainModule.FileName.StartsWith($caseRoot+'\',[StringComparison]::OrdinalIgnoreCase)) {
                        $process.Kill(); $process.WaitForExit()
                    }
                }
            }
        }
    }
    Write-Output ('Fixture artifacts: '+$testRoot)
    exit ([int]($failures -gt 0))
}
$modes = @('success', 'generic-title', 'resume', 'overlapping-pages', 'persistent-overlap', 'history-text', 'wrong-step', 'disabled', 'save-error', 'wrong-dialog', 'missing-final', 'blocked')
if ($RequestedModes) { $modes = $RequestedModes }
if ($IntegrationExecutable) { $modes += 'cpp-wrapper' }
foreach ($mode in $modes) {
    $caseRoot = Join-Path $testRoot ($mode + ' space [literal]')
    $null = New-Item -ItemType Directory -Path $caseRoot
    $exe = Join-Path $caseRoot 'GameCenter.exe'
    Copy-Item -LiteralPath $binary -Destination $exe
    $process = $null
    try {
        $process = Start-Process -FilePath $exe -ArgumentList $mode -WindowStyle Hidden -PassThru
        $traceFile = Join-Path $caseRoot 'trace.txt'
        $ready = [Diagnostics.Stopwatch]::StartNew()
        while (-not [IO.File]::Exists($traceFile) -and $ready.Elapsed.TotalSeconds -lt 10) { Start-Sleep -Milliseconds 50 }
        if ($mode -eq 'blocked') { Start-Sleep -Milliseconds 300 }
        if ($mode -eq 'cpp-wrapper') {
            & $IntegrationExecutable --configuration-fixture $exe
            if ($LASTEXITCODE -ne 0) { ++$failures }
            Write-Output ('cpp-wrapper: ' + ($LASTEXITCODE -eq 0))
            continue
        }
        $output = & powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $scriptPath -GameCenterPath $exe -TimeoutSeconds 8
        $exitCode = $LASTEXITCODE
        $result = $output | ConvertFrom-Json
        $trace = [IO.File]::ReadAllText($traceFile)
        $success = if ($mode -in @('success', 'generic-title', 'resume', 'overlapping-pages', 'history-text')) {
            $exitCode -eq 0 -and $result.success -and $result.configurationVerified -and $result.completedSteps -eq 9 -and
            $result.confirmedDialogs -eq 3 -and $trace -match 'ok:3' -and
            [regex]::Matches($trace, 'next:').Count -eq 8 -and [regex]::Matches($trace, '(?m)^save\r?$').Count -eq 1
        } else {
            $expectedStage = @{
                'wrong-step' = 'step_4'; 'disabled' = 'step_3'; 'save-error' = 'confirmation_1'
                'wrong-dialog' = 'confirmation_2'; 'missing-final' = 'confirmation_3'; 'blocked' = 'validation'
                'persistent-overlap' = 'step_3'
            }[$mode]
            $exitCode -ne 0 -and -not $result.success -and -not $result.configurationVerified -and
            $result.stage -eq $expectedStage -and $trace -notmatch 'ERROR_ACCEPTED|WRONG_ACCEPTED|WRONG_ANSWER|WRONG_PAGE|DUPLICATE'
        }
        if ($mode -eq 'resume' -and [regex]::Matches($trace, 'back:').Count -ne 8) { $success = $false }
        if ($trace -match 'DUPLICATE|WRONG_PAGE') { $success = $false }
        if ($mode -eq 'persistent-overlap' -and ($exitCode -ne 4 -or $trace -match '(?m)^save\r?$' -or [regex]::Matches($trace, 'next:').Count -ne 2)) { $success = $false }
        if (-not $success) { ++$failures }
        Write-Output ("{0}: {1}; exit={2}; stage={3}; {4}" -f $mode, $success, $exitCode, $result.stage, $result.message)
        if (-not $success) { Write-Output $trace }
    } finally {
        # Only our dedicated fixture is stopped; real GameCenter processes are untouched.
        if ($process -and -not $process.HasExited) { $process.Kill(); $process.WaitForExit() }
    }
}
$output = & powershell.exe -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $scriptPath -GameCenterPath $binary -TimeoutSeconds 5
$result = $output | ConvertFrom-Json
if ($LASTEXITCODE -eq 0 -or $result.success -or $result.controllerPid -ne 0) { ++$failures }
Write-Output ('not-running: ' + (-not $result.success) + '; ' + $result.message)
Write-Output ('Fixture artifacts: ' + $testRoot)
exit ([int]($failures -gt 0))
