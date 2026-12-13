#requires -Version 5.1
param([string]$IntegrationExecutable, [string]$ConfigurationScript, [Alias('Modes')][string[]]$RequestedModes)
$ErrorActionPreference = 'Stop'
$testRoot = Join-Path ([IO.Path]::GetTempPath()) ('AutoPy-config-fixture-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $testRoot
$scriptPath = Join-Path $PSScriptRoot '..\tools\Configure-BlueGameCenter.ps1'
if ($ConfigurationScript) { $scriptPath = $ConfigurationScript }
$binary = Join-Path $testRoot 'GameCenter.exe'
Add-Type -Path (Join-Path $PSScriptRoot 'GameCenterConfigurationFixture.cs') -ReferencedAssemblies System.Windows.Forms,System.Drawing -OutputAssembly $binary -OutputType WindowsApplication
$failures = 0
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
