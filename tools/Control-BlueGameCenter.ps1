#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Position=0)][string]$GameCenterPath,
    [Parameter(Position=1)][string]$Action,
    [int]$TimeoutSeconds = 300,
    [int]$ControllerTimeoutSeconds = 15,
    [string]$ResultFile,
    [string]$ServerExePath,
    [string]$ServerLogDirectory,
    [string]$ActivationConfigPath,
    [switch]$SkipServerVerification,
    [switch]$InspectOnly,
    [switch]$OpenOnly,
    [int]$PreparedControllerPid = 0,
    [string]$StartButtonText = [regex]::Unescape('\u542f\u52a8\u6e38\u620f\u670d\u52a1\u5668'),
    [string]$StopButtonText = [regex]::Unescape('\u505c\u6b62\u6e38\u620f\u670d\u52a1\u5668')
)
$ErrorActionPreference = 'Stop'
$exitCode = 3
$resultClock = [Diagnostics.Stopwatch]::StartNew()
$result = [ordered]@{
    schemaVersion=1; invocationId=[guid]::NewGuid().ToString('N')
    success=$false; operationSucceeded=$false; exitCode=3; action=$Action
    inspectOnly=[bool]$InspectOnly; gameCenterPath=$GameCenterPath; controllerPid=$null
    state='unknown'; serverVerified=$false; controllerExited=$false; verification='not_verified'
    serverExePath=$null; serverPid=$null; stage='validation'; message=''
    activationDetected=$false; activationAttempts=0
    gatewayActivationDetected=$false; gatewayActivationAttempts=0
    finishedAtUtc=$null; elapsedSeconds=0; resultFile=$ResultFile
}
function Convert-ResultJson {
    $json = $result | ConvertTo-Json -Compress -Depth 5
    return [regex]::Replace($json,'[^\x00-\x7f]',{param($m) '\u{0:x4}' -f [int][char]$m.Value[0]})
}
function Finish-Result([int]$code,[string]$message) {
    $result.exitCode=$code; $result.success=($code -eq 0); $result.operationSucceeded=($code -eq 0)
    $result.message=$message; $result.finishedAtUtc=[DateTime]::UtcNow.ToString('o')
    $result.elapsedSeconds=[math]::Round($resultClock.Elapsed.TotalSeconds,3)
    if ($ResultFile) {
        $temporary=$null
        try {
            $outputPath=[IO.Path]::GetFullPath($ResultFile)
            if ([IO.Path]::GetExtension($outputPath) -ine '.json') { throw 'ResultFile must have a .json extension.' }
            $result.resultFile=$outputPath
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($outputPath))
            $temporary=$outputPath+'.'+$result.invocationId+'.tmp'
            [IO.File]::WriteAllText($temporary,(Convert-ResultJson)+[Environment]::NewLine,[Text.Encoding]::ASCII)
            if ([IO.File]::Exists($outputPath)) { [IO.File]::Replace($temporary,$outputPath,[System.Management.Automation.Language.NullString]::Value) }
            else { [IO.File]::Move($temporary,$outputPath) }
        } catch {
            $code=6; $result.exitCode=6; $result.success=$false; $result.stage='result_output'
            $result.message=$message+' Result file error: '+$_.Exception.Message
            if ($temporary -and [IO.File]::Exists($temporary)) { try { [IO.File]::Delete($temporary) } catch { } }
        }
    }
    Write-Output (Convert-ResultJson)
    exit $code
}
try {
    $exitCode = 2
    if ([string]::IsNullOrWhiteSpace($GameCenterPath) -or $Action -notin @('0','1')) {
        throw 'Usage: Control-BlueGameCenter.ps1 "X:\full path\controller.exe" 1|0'
    }
    if ($TimeoutSeconds -lt 5 -or $TimeoutSeconds -gt 3600) { throw 'TimeoutSeconds must be between 5 and 3600.' }
    if ($ControllerTimeoutSeconds -lt 1 -or $ControllerTimeoutSeconds -gt 3600) { throw 'Invalid ControllerTimeoutSeconds.' }
    if ($PreparedControllerPid -lt 0 -or (($OpenOnly -or $PreparedControllerPid -gt 0) -and $Action -ne '1') -or
        ($OpenOnly -and ($InspectOnly -or $PreparedControllerPid -gt 0))) { throw 'Invalid controller preparation options.' }
    $ControllerTimeoutSeconds=[math]::Min($ControllerTimeoutSeconds,$TimeoutSeconds)
    if ($ResultFile -and [IO.Path]::GetExtension([IO.Path]::GetFullPath($ResultFile)) -ine '.json') { throw 'ResultFile must have a .json extension.' }
    if ($GameCenterPath -notmatch '^[A-Za-z]:[\\/]') { throw 'An absolute drive-qualified EXE path is required.' }
    if (-not (Test-Path -LiteralPath $GameCenterPath -PathType Leaf)) { throw "EXE not found: $GameCenterPath" }
    $target = (Get-Item -LiteralPath $GameCenterPath -Force).FullName
    if ([IO.Path]::GetExtension($target) -ine '.exe') { throw 'The supplied file must have an .exe extension.' }
    $result.gameCenterPath=$target
    if ($Action -eq '1' -and -not $InspectOnly) {
        # 启动前确认控制台实际使用的目录，避免旧配置启动其他版本。
        $result.stage='configuration'
        $expectedRoot=[IO.Path]::GetDirectoryName($target)
        $configPath=Join-Path $expectedRoot 'Config.ini'
        if (-not [IO.File]::Exists($configPath)) { throw "Missing controller configuration: $configPath" }
        $configText=[IO.File]::ReadAllText($configPath,[Text.Encoding]::GetEncoding(936))
        $rootMatches=[regex]::Matches($configText,'(?im)^GameDirectory\s*=\s*([^\r\n]+)')
        if ($rootMatches.Count -ne 1) { throw 'Config.ini must contain exactly one GameDirectory.' }
        $configuredRoot=$rootMatches[0].Groups[1].Value.Trim().Trim('"')
        if ($configuredRoot -notmatch '^[A-Za-z]:[\\/]') { throw 'Config.ini GameDirectory must be an absolute path.' }
        $configuredRoot=[IO.Path]::GetFullPath($configuredRoot).TrimEnd('\','/')
        if ($configuredRoot -ine $expectedRoot.TrimEnd('\','/')) {
            throw "Config.ini GameDirectory points to a different server: $configuredRoot; expected: $expectedRoot. Run path replacement before starting."
        }
        # 只检查当前配置要求启动的组件；缺失时不打开控制台，避免弹窗阻塞启动流程。
        $missingComponents=@()
        foreach ($component in @(
            @{ Section='LoginServer'; Relative='LoginSrv\LoginSrv.exe'; CountKey='' },
            @{ Section='SelGate'; Relative='SelGate\SelGate.exe'; CountKey='GateCount' }
        )) {
            $sectionPattern='(?ms)^\['+[regex]::Escape($component.Section)+'\][^\r\n]*\r?\n(?<body>.*?)(?=^\[|\z)'
            $section=[regex]::Match($configText,$sectionPattern)
            if (-not $section.Success) { continue }
            $body=$section.Groups['body'].Value
            if ($body -notmatch '(?m)^GetStart[ \t]*=[ \t]*1[ \t]*\r?$') { continue }
            if ($component.CountKey) {
                $count=[regex]::Match($body,'(?m)^'+[regex]::Escape($component.CountKey)+'[ \t]*=[ \t]*(\d+)[ \t]*\r?$')
                if ($count.Success -and [int]$count.Groups[1].Value -eq 0) { continue }
            }
            $componentPath=Join-Path $expectedRoot $component.Relative
            if (-not [IO.File]::Exists($componentPath)) {
                $missingComponents += $component.Section+': '+$componentPath
            }
        }
        if ($missingComponents.Count -gt 0) {
            $result.verification='missing_components'
            throw ('Missing enabled server components: '+($missingComponents -join '; ')+'. Supply clean matching files and review antivirus quarantine.')
        }
    }
    if (-not $SkipServerVerification -and -not $InspectOnly -and -not $OpenOnly) {
        if (-not $ServerExePath) {
            $root=[IO.Path]::GetDirectoryName($target)
            $config=Join-Path $root 'Config.ini'
            if ([IO.File]::Exists($config)) {
                $configText=[IO.File]::ReadAllText($config,[Text.Encoding]::GetEncoding(936))
                $rootMatch=[regex]::Match($configText,'(?im)^GameDirectory\s*=\s*([^\r\n]+)')
                if ($rootMatch.Success) { $root=$rootMatch.Groups[1].Value.Trim().Trim('"') }
            }
            $ServerExePath=Join-Path $root 'Mir200\M2Server.exe'
        }
        if ($ServerExePath -notmatch '^[A-Za-z]:[\\/]' -or -not (Test-Path -LiteralPath $ServerExePath -PathType Leaf)) {
            throw 'Cannot locate the game engine EXE. Supply -ServerExePath with its full path, or explicitly request -SkipServerVerification for UI-only control.'
        }
        $ServerExePath=(Get-Item -LiteralPath $ServerExePath -Force).FullName
        $result.serverExePath=$ServerExePath
        if (-not $ServerLogDirectory) { $ServerLogDirectory=Join-Path ([IO.Path]::GetDirectoryName($ServerExePath)) 'Log' }
    }
    $exitCode = 3
    $result.stage='controller'
    if (-not ('BlueWindowApi' -as [type])) { Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class BlueWindowApi {
    public delegate bool EnumProc(IntPtr h, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr h, EnumProc cb, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll", SetLastError=true)] static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern IntPtr SendMessageTimeout(IntPtr h,uint msg,IntPtr w,StringBuilder text,uint flags,uint timeout,out IntPtr result);
    [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,int pid);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr h,int flags,StringBuilder path,ref int size);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static string ProcessPath(int pid) {
        IntPtr h=OpenProcess(0x1000,false,pid);
        if(h==IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
        try { int size=32768; var b=new StringBuilder(size);
            if(!QueryFullProcessImageName(h,0,b,ref size)) throw new System.ComponentModel.Win32Exception();
            return b.ToString();
        } finally { CloseHandle(h); }
    }
    public static string ReadText(IntPtr h) {
        var b=new StringBuilder(65536); IntPtr r;
        if(SendMessageTimeout(h,0x000D,new IntPtr(b.Capacity),b,2,500,out r)==IntPtr.Zero) return "";
        return b.ToString();
    }
    public static void SetText(IntPtr h, string text) {
        IntPtr result;
        if(SendMessageTimeout(h,0x000C,IntPtr.Zero,new StringBuilder(text),2,1000,out result)==IntPtr.Zero || result==IntPtr.Zero)
            throw new InvalidOperationException("Cannot write the activation input.");
        if(ReadText(h)!=text) throw new InvalidOperationException("Activation input readback did not match.");
    }
    public static IntPtr[] Windows(int pid) {
        var a=new List<IntPtr>();
        EnumWindows(delegate(IntPtr h,IntPtr d) { uint p; GetWindowThreadProcessId(h,out p); if(p==(uint)pid) a.Add(h); return true; },IntPtr.Zero);
        return a.ToArray();
    }
    public static IntPtr[] Children(IntPtr h) {
        var a=new List<IntPtr>();
        EnumChildWindows(h,delegate(IntPtr c,IntPtr d) { a.Add(c); return true; },IntPtr.Zero);
        return a.ToArray();
    }
    public static string Text(IntPtr h) { var b=new StringBuilder(8192); GetWindowText(h,b,b.Capacity); return b.ToString(); }
    public static string Class(IntPtr h) { var b=new StringBuilder(256); GetClassName(h,b,b.Capacity); return b.ToString(); }
    public static void Click(IntPtr h) {
        if(!IsWindowEnabled(h)) throw new InvalidOperationException("Button is disabled.");
        if(!PostMessage(h,0x00F5,IntPtr.Zero,IntPtr.Zero)) throw new System.ComponentModel.Win32Exception();
    }
    public static void Confirm(IntPtr dialog, IntPtr button) {
        if(!IsWindowEnabled(button)) throw new InvalidOperationException("Confirmation button is disabled.");
        if(Class(dialog) != "#32770" || GetParent(button) != dialog) {
            Click(button);
            return;
        }
        // A standard dialog may ignore BM_CLICK while another application has focus.
        // Dispatch the selected button's BN_CLICKED command to its own dialog.
        int controlId = GetDlgCtrlID(button);
        if(!PostMessage(dialog,0x0111,new IntPtr(controlId & 0xffff),button))
            throw new System.ComponentModel.Win32Exception();
    }
}
'@
    }
    function Normalize([string]$s) { return ($s.Replace('&','') -replace '\s|\([A-Za-z]\)|\uFF08[A-Za-z]\uFF09','') }
    function Is-Button([IntPtr]$h) { return [BlueWindowApi]::Class($h) -match '(?i)(Button|BitBtn)' }
    function Get-DialogText([IntPtr]$window, [IntPtr[]]$children) {
        return Normalize ((@([BlueWindowApi]::Text($window)) + @($children | ForEach-Object { [BlueWindowApi]::Text($_) })) -join ' ')
    }
    function Select-Confirmation([IntPtr]$window, [IntPtr[]]$children, [bool]$accept) {
        $caption = if ($accept) { '^(\u662f|Yes|\u786e\u5b9a|OK)$' } else { '^(\u5426|No|\u53d6\u6d88|Cancel)$' }
        $buttons = @($children | Where-Object { (Is-Button $_) -and (Normalize ([BlueWindowApi]::Text($_))) -match $caption })
        if ($buttons.Count -ne 1) { throw 'Expected confirmation was found, but its response button is ambiguous or unavailable.' }
        [BlueWindowApi]::Confirm($window,$buttons[0])
    }
    $closeQuestion = '\u662f\u5426\u786e\u8ba4\u5173\u95ed\u6e38\u620f\u63a7\u5236\u53f0'
    function Find-CloseConfirmation([int]$processId) {
        foreach ($window in [BlueWindowApi]::Windows($processId)) {
            if (-not [BlueWindowApi]::IsWindowVisible($window) -or -not [BlueWindowApi]::IsWindowEnabled($window)) { continue }
            $children = @([BlueWindowApi]::Children($window))
            if ((Get-DialogText $window $children) -match $closeQuestion) {
                [pscustomobject]@{ Window=$window; Children=$children }
            }
        }
    }
    function Close-Controller($process) {
        $result.stage='controller_exit'
        if (-not $process.HasExited -and -not $process.CloseMainWindow()) {
            throw 'Cannot request a normal GameCenter exit; check controller dialogs and permissions.'
        }
        $closingClock = [Diagnostics.Stopwatch]::StartNew()
        $confirmedClose = $false
        while (-not $process.WaitForExit(200) -and $closingClock.Elapsed.TotalSeconds -lt 10) {
            if ($confirmedClose) { continue }
            $dialogs = @(Find-CloseConfirmation $process.Id)
            if ($dialogs.Count -gt 1) { throw 'Multiple controller exit confirmations found.' }
            if ($dialogs.Count -eq 1) {
                Select-Confirmation $dialogs[0].Window $dialogs[0].Children $true
                $confirmedClose = $true
            }
        }
        if (-not $process.HasExited) {
            throw 'GameCenter did not exit within 10 seconds; check controller dialogs and permissions.'
        }
    }
    function Find-ExactProcess([string]$path) {
        foreach ($p in [Diagnostics.Process]::GetProcessesByName([IO.Path]::GetFileNameWithoutExtension($path))) {
            if ($p.HasExited) { continue }
            try { $actual=[BlueWindowApi]::ProcessPath($p.Id) }
            catch { throw 'Cannot read a process path. Run at the same privilege level as the controller and game engine.' }
            if ($actual -ieq $path) { Write-Output $p }
        }
    }
    function Test-EngineReady($process) {
        $pattern='\u670d\u52a1\u5668\u521d\u59cb\u5316\u6210\u529f'
        foreach ($window in [BlueWindowApi]::Windows($process.Id)) {
            foreach ($child in [BlueWindowApi]::Children($window)) {
                if ([BlueWindowApi]::Class($child) -match '(?i)(Edit|Memo)') {
                    if ([BlueWindowApi]::ReadText($child) -match $pattern) { return $true }
                }
            }
        }
        if (Test-Path -LiteralPath $ServerLogDirectory -PathType Container) {
            foreach ($file in @(Get-ChildItem -LiteralPath $ServerLogDirectory -File | Sort-Object LastWriteTime -Descending | Select-Object -First 3)) {
                if ($file.LastWriteTime -lt $process.StartTime.AddSeconds(-3)) { continue }
                $reader=$null; $stream=$null
                try {
                    $stream=[IO.File]::Open($file.FullName,[IO.FileMode]::Open,[IO.FileAccess]::Read,([IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete))
                    [void]$stream.Seek([math]::Max(0,$stream.Length-131072),[IO.SeekOrigin]::Begin)
                    $reader=New-Object IO.StreamReader($stream,[Text.Encoding]::GetEncoding(936))
                    foreach ($line in ($reader.ReadToEnd() -split '\r?\n')) {
                        if ($line -match $pattern -and $line -match '^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})') {
                            $stamp=[DateTime]::ParseExact($Matches[1],'yyyy-MM-dd HH:mm:ss',[Globalization.CultureInfo]::InvariantCulture)
                            if ($stamp -ge $process.StartTime.AddSeconds(-1)) { return $true }
                        }
                    }
                } catch { } finally { if ($reader) { $reader.Dispose() } elseif ($stream) { $stream.Dispose() } }
            }
        }
        return $false
    }
    # 配置只影响出现激活框的启动；损坏配置不能阻断无需激活的版本。
    $activationConfigurationError=$null
    if ($Action -eq '1' -and -not $InspectOnly -and -not $OpenOnly -and $ActivationConfigPath) {
        try {
            if (-not [IO.File]::Exists($ActivationConfigPath)) {
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName([IO.Path]::GetFullPath($ActivationConfigPath)))
                $defaults=[ordered]@{schemaVersion=1; activationCodes=@('XR9ZT-666Z8-JF3QR-RHKY5','RDY64-5XXM8-J7THW-MMVUT'); gatewayActivationCode='SFCZB-AAX3C-A8UN5-SHL63'}
                $stream=[IO.File]::Open($ActivationConfigPath,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::Read)
                try {
                    $bytes=[Text.Encoding]::UTF8.GetBytes(($defaults | ConvertTo-Json)+[Environment]::NewLine)
                    $stream.Write($bytes,0,$bytes.Length)
                } finally { $stream.Dispose() }
            } else {
                $saved=[IO.File]::ReadAllText($ActivationConfigPath,[Text.Encoding]::UTF8) | ConvertFrom-Json
                if ($saved.schemaVersion -eq 1 -and $null -eq $saved.PSObject.Properties['gatewayActivationCode']) {
                    # 只补充缺失字段，保留原来的 M2 激活码和用户扩展设置。
                    $saved | Add-Member -NotePropertyName gatewayActivationCode -NotePropertyValue 'SFCZB-AAX3C-A8UN5-SHL63'
                    $temporaryConfig=$ActivationConfigPath+'.'+[guid]::NewGuid().ToString('N')+'.tmp'
                    try {
                        [IO.File]::WriteAllText($temporaryConfig,($saved | ConvertTo-Json -Depth 10),[Text.UTF8Encoding]::new($false))
                        [IO.File]::Replace($temporaryConfig,$ActivationConfigPath,[System.Management.Automation.Language.NullString]::Value)
                    } finally { if ([IO.File]::Exists($temporaryConfig)) { [IO.File]::Delete($temporaryConfig) } }
                }
            }
        } catch {
            if (-not [IO.File]::Exists($ActivationConfigPath)) { $activationConfigurationError='Cannot prepare the activation configuration.' }
        }
    }
    $activation=@{ Codes=$null; Attempts=0; SubmittedAt=$null; ProcessId=0 }
    $gatewayActivations=@{}
    $gatewayExePath=Join-Path ([IO.Path]::GetDirectoryName($target)) 'RunGate\RunGate.exe'
    $gatewayExpectedPortCount=0
    if ($Action -eq '1' -and -not $InspectOnly -and -not $OpenOnly -and -not $SkipServerVerification -and [IO.File]::Exists($gatewayExePath)) {
        $gateSection=[regex]::Match($configText,'(?ims)^\[RunGate\][^\r\n]*\r?\n(?<body>.*?)(?=^\[|\z)')
        if ($gateSection.Success -and $gateSection.Groups['body'].Value -notmatch '(?m)^GetStart[ \t]*=[ \t]*0[ \t]*\r?$') {
            $gateCount=[regex]::Match($gateSection.Groups['body'].Value,'(?m)^Count[ \t]*=[ \t]*(\d+)[ \t]*\r?$')
            if ($gateCount.Success) { $gatewayExpectedPortCount=[int]$gateCount.Groups[1].Value }
        }
    }
    # Count is the number of configured listening ports, not the process count.
    # Read the gateway's effective configuration after GameCenter starts it.
    function Get-GatewayPortStatus($gateways, [int]$expectedPortCount) {
        $status=[ordered]@{ Ready=$false; ExpectedPorts=@(); ListeningPorts=@(); MissingPorts=@(); Reason=''; Signature='' }
        if (@($gateways).Count -eq 0) {
            $status.Reason='No matching RunGate process is running.'
            return [pscustomobject]$status
        }
        $gatewayConfig=Join-Path ([IO.Path]::GetDirectoryName($gatewayExePath)) 'Config.ini'
        try {
            $text=[IO.File]::ReadAllText($gatewayConfig,[Text.Encoding]::GetEncoding(936))
            $portBlocks=@(foreach ($block in [regex]::Split($text,'(?m)^[ \t]*\[[^\]\r\n]+\][^\r\n]*\r?$')) {
                if ($block -match '(?im)^[ \t]*GatePort\d+[ \t]*=') { $block }
            })
            if ($portBlocks.Count -ne 1) { throw 'Expected exactly one section containing GatePortN settings.' }
            $block=$portBlocks[0]
            $counts=[regex]::Matches($block,'(?im)^[ \t]*Count[ \t]*=[ \t]*(\d+)[ \t]*(?:[;#][^\r\n]*)?\r?$')
            if ($counts.Count -ne 1) { throw 'Missing or ambiguous RunGate Count.' }
            $configuredCount=[int]$counts[0].Groups[1].Value
            if ($configuredCount -lt 1 -or $configuredCount -gt 65535) { throw 'Invalid RunGate Count.' }
            if ($expectedPortCount -gt 0 -and $configuredCount -ne $expectedPortCount) {
                throw "Controller Count=$expectedPortCount differs from RunGate Count=$configuredCount."
            }
            $ports=@(for ($i=1; $i -le $configuredCount; $i++) {
                $matchesForPort=[regex]::Matches($block,('(?im)^[ \t]*GatePort'+$i+'[ \t]*=[ \t]*(\d+)[ \t]*(?:[;#][^\r\n]*)?\r?$'))
                if ($matchesForPort.Count -ne 1) { throw "Missing or ambiguous GatePort$i." }
                $port=[int]$matchesForPort[0].Groups[1].Value
                if ($port -lt 1 -or $port -gt 65535) { throw "Invalid GatePort$i." }
                $port
            })
            if (@($ports | Sort-Object -Unique).Count -ne $configuredCount) { throw 'Duplicate configured RunGate listening ports.' }
            $status.ExpectedPorts=@($ports | Sort-Object)
        } catch {
            $status.Reason='RunGate port configuration could not be verified: '+$_.Exception.Message
            return [pscustomobject]$status
        }
        try {
            $gatewayIds=@($gateways | ForEach-Object { $_.Id })
            # Query actual TCP listeners and accept only owners with the exact RunGate EXE path.
            $listeners=@(Get-NetTCPConnection -State Listen -ErrorAction Stop | Where-Object { $_.OwningProcess -in $gatewayIds })
            $status.ListeningPorts=@($listeners | ForEach-Object { [int]$_.LocalPort } | Sort-Object -Unique)
            $status.MissingPorts=@($status.ExpectedPorts | Where-Object { $_ -notin $status.ListeningPorts })
            $status.Signature=(@($listeners | Where-Object { $_.LocalPort -in $status.ExpectedPorts } | ForEach-Object { "$($_.OwningProcess):$($_.LocalPort)" } | Sort-Object -Unique) -join ',')
            $status.Ready=($status.MissingPorts.Count -eq 0)
            if (-not $status.Ready) { $status.Reason='Missing RunGate TCP listeners: '+($status.MissingPorts -join ',') }
        } catch {
            $status.Reason='RunGate TCP listener query failed: '+$_.Exception.Message
        }
        return [pscustomobject]$status
    }
    function Fail-Activation([string]$reason) {
        $result.stage='activation'; $result.verification='activation_failed'
        throw $reason
    }
    function Fail-GatewayActivation([string]$reason) {
        $result.stage='gateway_activation'; $result.verification='gateway_activation_failed'
        throw $reason
    }
    function Submit-Activation([IntPtr]$window,[string]$code) {
        $children=@([BlueWindowApi]::Children($window) | Where-Object { [BlueWindowApi]::IsWindowVisible($_) -and [BlueWindowApi]::IsWindowEnabled($_) })
        $inputs=@($children | Where-Object { [BlueWindowApi]::Class($_) -match '(?i)(^T?Edit$|\.EDIT\.)' })
        $confirm=@($children | Where-Object { (Is-Button $_) -and (Normalize ([BlueWindowApi]::Text($_))) -match '^(OK|\u786e\u5b9a)$' })
        if ($inputs.Count -ne 1 -or $confirm.Count -ne 1) { throw 'Activation input or confirmation button is ambiguous or unavailable.' }
        [BlueWindowApi]::SetText($inputs[0],$code.Trim())
        [BlueWindowApi]::Confirm($window,$confirm[0])
    }
    function Handle-GatewayActivation {
        $pending=$false
        $gateways=@(Find-ExactProcess $gatewayExePath)
        foreach ($submittedId in @($gatewayActivations.Keys)) {
            if ($submittedId -notin @($gateways | ForEach-Object { $_.Id })) {
                Fail-GatewayActivation 'The matching gateway exited before startup completed.'
            }
        }
        foreach ($gateway in $gateways) {
            $prompts=@(foreach ($window in [BlueWindowApi]::Windows($gateway.Id)) {
                if ([BlueWindowApi]::IsWindowVisible($window) -and
                    (Normalize ([BlueWindowApi]::Text($window))) -eq [regex]::Unescape('\u6e38\u620f\u7f51\u5173') -and
                    (Get-DialogText $window @([BlueWindowApi]::Children($window))) -match '\u8bf7\u8f93\u5165\u7a0b\u5e8f\u6fc0\u6d3b\u7801') { $window }
            })
            if ($prompts.Count -gt 1) { Fail-GatewayActivation 'Multiple activation dialogs belong to the same gateway.' }
            if ($prompts.Count -eq 0) { continue }
            $pending=$true; $result.gatewayActivationDetected=$true
            if ($gatewayActivations.ContainsKey($gateway.Id)) {
                if ($gatewayActivations[$gateway.Id].Elapsed.TotalSeconds -ge 3) {
                    Fail-GatewayActivation 'The configured gateway activation code was submitted, but its dialog is still open.'
                }
                continue
            }
            if (-not [BlueWindowApi]::IsWindowEnabled($prompts[0])) { continue }
            try {
                if ($activationConfigurationError -or -not $ActivationConfigPath) { throw 'Configuration unavailable.' }
                $configuration=[IO.File]::ReadAllText($ActivationConfigPath,[Text.Encoding]::UTF8) | ConvertFrom-Json
                $code=$configuration.gatewayActivationCode
                if ($configuration.schemaVersion -ne 1 -or $code -isnot [string] -or
                    [string]::IsNullOrWhiteSpace($code) -or $code -match '[\r\n]' -or $code.Length -gt 256) { throw 'Invalid gateway activation configuration.' }
                Submit-Activation $prompts[0] $code
            } catch { Fail-GatewayActivation 'Cannot submit gatewayActivationCode; check server_activation.json and the gateway activation dialog.' }
            $gatewayActivations[$gateway.Id]=[Diagnostics.Stopwatch]::StartNew()
            ++$result.gatewayActivationAttempts
            [Console]::Error.WriteLine("Gateway activation submitted to the matching RunGate PID=$($gateway.Id).")
        }
        return $pending
    }
    function Handle-EngineActivation {
        $engines=@(Find-ExactProcess $ServerExePath)
        if ($engines.Count -gt 1) { throw 'Multiple matching engine processes found.' }
        if ($activation.Attempts -gt 0 -and ($engines.Count -ne 1 -or $engines[0].Id -ne $activation.ProcessId)) {
            Fail-Activation 'The engine exited or changed before activation completed.'
        }
        if ($engines.Count -eq 0) { return $false }
        $prompts=@(foreach ($window in [BlueWindowApi]::Windows($engines[0].Id)) {
            if ([BlueWindowApi]::IsWindowVisible($window) -and
                (Normalize ([BlueWindowApi]::Text($window))) -eq [regex]::Unescape('\u7a0b\u5e8f\u6fc0\u6d3b\u7801')) {
                $window
            }
        })
        if ($prompts.Count -gt 1) { Fail-Activation 'Multiple activation dialogs found; refusing ambiguous input.' }
        if ($prompts.Count -eq 0) { return $false }
        $result.activationDetected=$true
        if (-not [BlueWindowApi]::IsWindowEnabled($prompts[0])) {
            if ($activation.SubmittedAt -and $activation.SubmittedAt.Elapsed.TotalSeconds -ge 10) {
                Fail-Activation 'The activation dialog is blocked by another engine dialog; check the engine prompt.'
            }
            return $true
        }
        if ($activation.SubmittedAt -and $activation.SubmittedAt.Elapsed.TotalSeconds -lt 3) { return $true }
        if ($activation.Attempts -ge 2) { Fail-Activation 'Both configured activation codes were tried, but the activation dialog is still open.' }
        if ($null -eq $activation.Codes) {
            if ($activationConfigurationError) { Fail-Activation $activationConfigurationError }
            try {
                if (-not $ActivationConfigPath) { throw 'Missing configuration path.' }
                $configuration=[IO.File]::ReadAllText($ActivationConfigPath,[Text.Encoding]::UTF8) | ConvertFrom-Json
                $codes=@($configuration.activationCodes)
                if ($configuration.schemaVersion -ne 1 -or $codes.Count -ne 2) { throw 'Invalid configuration schema.' }
                foreach ($code in $codes) {
                    if ($code -isnot [string] -or [string]::IsNullOrWhiteSpace($code) -or $code -match '[\r\n]' -or $code.Length -gt 256) {
                        throw 'Invalid activation code.'
                    }
                }
                $activation.Codes=$codes
            } catch { Fail-Activation 'Cannot read two activation codes from server_activation.json; check its JSON format and activationCodes.' }
        }
        try {
            Submit-Activation $prompts[0] $activation.Codes[$activation.Attempts]
        } catch { Fail-Activation 'Cannot submit the activation code; check the engine window and process permissions.' }
        ++$activation.Attempts; $result.activationAttempts=$activation.Attempts
        $activation.ProcessId=$engines[0].Id
        $activation.SubmittedAt=[Diagnostics.Stopwatch]::StartNew()
        [Console]::Error.WriteLine("Activation dialog detected; submitted configured code #$($activation.Attempts) to the matching engine.")
        return $true
    }
    $startName = Normalize $StartButtonText
    $stopName = Normalize $StopButtonText
    if (-not $startName -or -not $stopName -or $startName -eq $stopName) { throw 'Start/stop captions must be distinct and nonempty.' }
    $matching = @(Find-ExactProcess $target)
    if ($matching.Count -gt 1) { throw 'Multiple processes use the supplied EXE path; close extra instances first.' }
    if ($PreparedControllerPid -gt 0 -and ($matching.Count -ne 1 -or $matching[0].Id -ne $PreparedControllerPid)) {
        throw 'The prepared GameCenter process changed or exited; refusing to restart or use another controller.'
    }
    if ($matching.Count -eq 1 -and -not $InspectOnly) {
        $threads = @($matching[0].Threads)
        $suspended = @($threads | Where-Object {
            $_.ThreadState -eq [Diagnostics.ThreadState]::Wait -and
            $_.WaitReason -eq [Diagnostics.ThreadWaitReason]::Suspended
        })
        if ($threads.Count -gt 0 -and $suspended.Count -eq $threads.Count) {
            $result.controllerPid=$matching[0].Id
            $result.verification='controller_suspended'
            throw "GameCenter is suspended (PID $($matching[0].Id)); close the suspended instance and retry."
        }
    }
    $controllerConfig = Join-Path ([IO.Path]::GetDirectoryName($target)) 'Config.ini'
    $reloadConfiguration = $false
    # 配置向导已完成保存和重新加载时，按已验证的 PID 继续启动，不再因配置时间变化重开控制台。
    if ($matching.Count -eq 1 -and $Action -eq '1' -and -not $InspectOnly -and $PreparedControllerPid -eq 0 -and
        [IO.File]::Exists($controllerConfig) -and
        [IO.File]::GetLastWriteTime($controllerConfig) -gt $matching[0].StartTime) {
        $controls = @(
            foreach ($window in [BlueWindowApi]::Windows($matching[0].Id)) {
                foreach ($child in [BlueWindowApi]::Children($window)) {
                    if ((Is-Button $child) -and
                        (Normalize ([BlueWindowApi]::Text($child))) -eq $startName -and
                        [BlueWindowApi]::IsWindowEnabled($window) -and
                        [BlueWindowApi]::IsWindowEnabled($child)) { $child }
                }
            }
        )
        $reloadConfiguration = $controls.Count -eq 1
    }
    if ($reloadConfiguration) {
        [Console]::Error.WriteLine('Reloading stopped GameCenter because Config.ini changed after it started.')
        $previous = $matching[0]
        Close-Controller $previous
        $matching = @()
    }
    if ($matching.Count -eq 1) { $controller = $matching[0] }
    elseif ($InspectOnly) { throw 'InspectOnly: the specified controller is not running.' }
    else {
        # Use literal paths. Start-Process may treat brackets in paths as wildcards.
        $startInfo = New-Object Diagnostics.ProcessStartInfo
        $startInfo.FileName = $target
        $startInfo.WorkingDirectory = [IO.Path]::GetDirectoryName($target)
        $startInfo.UseShellExecute = $true
        $startInfo.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
        $controller = [Diagnostics.Process]::Start($startInfo)
    }
    $result.controllerPid=$controller.Id
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $clicked = $false
    $confirmed = $false
    $closePrompt = [IntPtr]::Zero
    $desired = if ($Action -eq '1') { 'running' } else { 'stopped' }
    $question = if ($Action -eq '1') { '\u662f\u5426\u786e\u8ba4\u542f\u52a8\u6e38\u620f\u670d\u52a1\u5668' } else { '\u662f\u5426\u786e\u8ba4\u505c\u6b62\u6e38\u620f\u670d\u52a1\u5668' }
    $readyPid=0; $stableClock=$null; $gatewayStableClock=$null; $gatewayPids=''; $gatewayPortSignature=''; $lastReason='Waiting for the controller UI.'
    $controlsSeen=$false
    [Console]::Error.WriteLine("Controller PID=$($controller.Id); requested state=$desired; EXE=$target")
    while ($clock.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
        $controller.Refresh()
        if ($controller.HasExited) { throw 'Controller exited before its requested operation completed.' }
        $activationPending=$false
        if ($Action -eq '1' -and -not $InspectOnly -and -not $OpenOnly -and -not $SkipServerVerification) {
            # 同一轮先处理网关；网关弹窗未消失时不能向 M2 提交激活码。
            $activationPending=Handle-GatewayActivation
            if (-not $activationPending) { $activationPending=Handle-EngineActivation }
        }
        $buttons = @()
        foreach ($window in [BlueWindowApi]::Windows($controller.Id)) {
            $children = @([BlueWindowApi]::Children($window))
            if ([BlueWindowApi]::IsWindowVisible($window) -and [BlueWindowApi]::IsWindowEnabled($window)) {
                $dialogText = Get-DialogText $window $children
                if ($dialogText -match $closeQuestion) {
                    if ($InspectOnly -or $OpenOnly) { throw 'GameCenter is waiting for confirmation to close the controller.' }
                    if ($closePrompt -ne $window) {
                        Select-Confirmation $window $children $false
                        $closePrompt = $window
                    }
                    $lastReason='Waiting for GameCenter to dismiss the controller exit confirmation.'
                } elseif (-not $InspectOnly -and -not $OpenOnly -and -not $confirmed -and $dialogText -match $question) {
                    Select-Confirmation $window $children $true
                    $clicked = $true; $confirmed = $true
                } elseif ([BlueWindowApi]::Class($window) -eq '#32770' -and $dialogText) {
                    $result.verification='controller_dialog'
                    throw "GameCenter displayed an unexpected dialog; startup stopped: $dialogText"
                }
            }
            foreach ($child in $children) {
                if (-not (Is-Button $child)) { continue }
                $caption = Normalize ([BlueWindowApi]::Text($child))
                if ($caption -eq $startName -or $caption -eq $stopName) {
                    $buttons += [pscustomobject]@{ Handle=$child; Caption=$caption; Enabled=([BlueWindowApi]::IsWindowEnabled($window) -and [BlueWindowApi]::IsWindowEnabled($child)) }
                }
            }
        }
        if ($buttons.Count -gt 1) { throw 'Multiple start/stop controls found; this controller version needs a narrower control selector.' }
        if ($buttons.Count -eq 1) { $controlsSeen=$true }
        if (-not $controlsSeen -and $clock.Elapsed.TotalSeconds -ge $ControllerTimeoutSeconds) {
            $result.verification='controller_unavailable'
            throw "GameCenter did not expose its start/stop controls within $ControllerTimeoutSeconds seconds (PID $($controller.Id)). Check suspended processes, controller dialogs and permissions."
        }
        if ($buttons.Count -eq 1 -and $buttons[0].Enabled) {
            $button = $buttons[0]
            $state = if ($button.Caption -eq $stopName) { 'running' } else { 'stopped' }
            $result.state=$state
            if ($InspectOnly) { $result.verification='controller_only'; Finish-Result 0 'Inspection complete; no button was clicked.' }
            if ($OpenOnly) {
                $result.verification='controller_ready'
                Finish-Result 0 'Controller is ready; no game-server start button was clicked.'
            }
            if ($state -eq $desired) {
                if ($SkipServerVerification) { $result.verification='controller_only'; Finish-Result 0 "Controller reports $desired; game-engine verification was explicitly skipped." }
                $result.stage='server_verification'
                if ($Action -eq '1') {
                    # 即使磁盘配置已修正，也不能把控制台缓存的旧目录当作正确启动。
                    foreach ($childEngine in @(Get-CimInstance Win32_Process -Filter ("ParentProcessId = "+$controller.Id+" AND Name = 'M2Server.exe'"))) {
                        if (-not $childEngine.ExecutablePath -or $childEngine.ExecutablePath -ine $ServerExePath) {
                            throw 'Controller is running an engine from another directory. Stop that controller before retrying.'
                        }
                    }
                }
                $servers=@(Find-ExactProcess $ServerExePath)
                if ($Action -eq '0' -and $servers.Count -eq 0) {
                    # 先确认引擎停止，再正常退出本次匹配的控制台，避免提前退出影响服务端保存。
                    Close-Controller $controller
                    if (@(Find-ExactProcess $target).Count -gt 0 -or @(Find-ExactProcess $ServerExePath).Count -gt 0) {
                        throw 'GameCenter or the matching engine is still running after shutdown.'
                    }
                    $result.controllerExited=$true
                    $result.serverVerified=$true; $result.verification='server_stopped'
                    Finish-Result 0 'Game server stopped; the matching engine and GameCenter have exited.'
                }
                if ($Action -eq '1' -and $servers.Count -eq 1) {
                    $result.serverPid=$servers[0].Id
                    $gateways=@(Find-ExactProcess $gatewayExePath)
                    $currentGatewayPids=(@($gateways | ForEach-Object { $_.Id } | Sort-Object) -join ',')
                    $gatewayRequired=($gatewayExpectedPortCount -gt 0 -or $result.gatewayActivationDetected)
                    $gatewayReason=''
                    $gatewaysReady=(-not $gatewayRequired)
                    if ($gatewayRequired) {
                        $portStatus=Get-GatewayPortStatus $gateways $gatewayExpectedPortCount
                        if ($activationPending -or -not $portStatus.Ready -or $currentGatewayPids -ne $gatewayPids -or $portStatus.Signature -ne $gatewayPortSignature) {
                            $gatewayStableClock=$null
                        }
                        $gatewayPortSignature=$portStatus.Signature
                        if (-not $activationPending -and $portStatus.Ready -and $null -eq $gatewayStableClock) {
                            $gatewayStableClock=[Diagnostics.Stopwatch]::StartNew()
                        }
                        $gatewaysReady=(-not $activationPending -and $portStatus.Ready -and $null -ne $gatewayStableClock -and $gatewayStableClock.Elapsed.TotalSeconds -ge 2)
                        $gatewayReason=if ($portStatus.Reason) { $portStatus.Reason } else { 'Waiting for RunGate listener stability.' }
                        $gatewayReason+=' Expected ports=['+($portStatus.ExpectedPorts -join ',')+']; Listening ports=['+($portStatus.ListeningPorts -join ',')+']; Matching RunGate processes='+$gateways.Count+'.'
                    } else {
                        $gatewayStableClock=$null; $gatewayPortSignature=''
                    }
                    $gatewayPids=$currentGatewayPids
                    if (-not $activationPending -and $readyPid -ne $servers[0].Id -and (Test-EngineReady $servers[0])) {
                        $readyPid=$servers[0].Id; $stableClock=[Diagnostics.Stopwatch]::StartNew()
                    }
                    if (-not $activationPending -and $gatewaysReady -and $readyPid -eq $servers[0].Id -and $stableClock.Elapsed.TotalSeconds -ge 2) {
                        $result.serverVerified=$true; $result.verification='m2_initialized'
                        Finish-Result 0 'Game server started; engine initialization was observed and the process remained alive for two seconds.'
                    }
                    $reasons=@()
                    if ($activationPending) { $reasons+='An activation dialog is still pending.' }
                    if ($readyPid -ne $servers[0].Id) { $reasons+='M2 initialization marker not yet observed.' }
                    elseif ($null -eq $stableClock -or $stableClock.Elapsed.TotalSeconds -lt 2) { $reasons+='Waiting for M2 process stability.' }
                    if (-not $gatewaysReady) { $reasons+=$gatewayReason }
                    $lastReason='Controller is running; '+($reasons -join ' ')
                } else {
                    $readyPid=0; $stableClock=$null; $gatewayStableClock=$null; $gatewayPortSignature=''
                    $lastReason='The matching engine process count does not match the requested server state.'
                }
            }
            if ($state -ne $desired) { $gatewayStableClock=$null; $gatewayPortSignature='' }
            if ($state -ne $desired -and -not $clicked) {
                if ($Action -eq '1' -and -not $SkipServerVerification -and @(Find-ExactProcess $ServerExePath).Count -gt 0) {
                    throw 'Controller reports stopped but the matching engine is already running; refusing to start a duplicate engine.'
                }
                [BlueWindowApi]::Click($button.Handle); $clicked = $true
            }
        }
        Start-Sleep -Milliseconds 250
    }
    $exitCode = 4
    if ($result.gatewayActivationDetected) { Fail-GatewayActivation ('Startup did not complete after the gateway activation dialog was detected. '+$lastReason) }
    if ($result.activationDetected) { Fail-Activation ('Engine initialization did not complete after the activation dialog was detected. '+$lastReason) }
    throw ('Timeout: '+$lastReason+' Check controller dialogs, permissions and engine logs.')
} catch {
    [Console]::Error.WriteLine('ERROR: '+$_.Exception.Message)
    Finish-Result $exitCode $_.Exception.Message
}
