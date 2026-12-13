#requires -Version 5.1
[CmdletBinding()]
param(
    [string]$GameCenterPath,
    [int]$ControllerPid = 0,
    [int]$TimeoutSeconds = 90
)

# ASCII source is intentional: Windows PowerShell 5.1 may read BOM-less files as ANSI.
# Captions are expressed as Unicode escapes, and stdout is one ASCII-escaped JSON object.
$ErrorActionPreference = 'Stop'
$result = [ordered]@{
    success = $false; exitCode = 3; gameCenterPath = $GameCenterPath; controllerPid = 0
    completedSteps = 0; confirmedDialogs = 0; configurationVerified = $false
    verification = 'not_verified'; stage = 'validation'; message = ''
}
$code = 2
$mutex = $null
$locked = $false
try {
    if ($TimeoutSeconds -lt 5 -or $TimeoutSeconds -gt 300) { throw 'TimeoutSeconds must be between 5 and 300.' }
    if ($ControllerPid -lt 0) { throw 'ControllerPid must not be negative.' }
    if ($GameCenterPath -notmatch '^[A-Za-z]:[\\/]' -or -not [IO.File]::Exists($GameCenterPath)) {
        throw 'An existing absolute GameCenter EXE path is required.'
    }
    $target = (Get-Item -LiteralPath $GameCenterPath -Force).FullName
    if ([IO.Path]::GetExtension($target) -ine '.exe') { throw 'Expected an EXE path.' }
    $result.gameCenterPath = $target
    $code = 3
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes, WindowsBase
    Add-Type -ReferencedAssemblies UIAutomationClient, UIAutomationTypes, WindowsBase -TypeDefinition @'
using System;
using System.Text;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Windows.Automation;
public static class BlueConfigurationUi {
    public delegate bool EnumProc(IntPtr h, IntPtr data);
    public sealed class PageInfo {
        public IntPtr Handle;
        public string Caption;
    }
    [StructLayout(LayoutKind.Sequential)] public struct Point { public int X, Y; }
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr data);
    [DllImport("user32.dll")] static extern bool EnumChildWindows(IntPtr root, EnumProc cb, IntPtr data);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder b, int n);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder b, int n);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr GetParent(IntPtr h);
    [DllImport("user32.dll")] static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out Rect r);
    [DllImport("user32.dll", SetLastError=true)] static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", SetLastError=true)] static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr w, IntPtr l, uint flags, uint timeout, out IntPtr result);
    [DllImport("kernel32.dll", SetLastError=true)] static extern IntPtr OpenProcess(uint access, bool inherit, int pid);
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr h, int flags, StringBuilder b, ref int n);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
    public static string ProcessPath(int pid) {
        IntPtr h = OpenProcess(0x1000, false, pid);
        if (h == IntPtr.Zero) throw new System.ComponentModel.Win32Exception();
        try {
            int n = 32768; var b = new StringBuilder(n);
            if (!QueryFullProcessImageName(h, 0, b, ref n)) throw new System.ComponentModel.Win32Exception();
            return b.ToString();
        } finally { CloseHandle(h); }
    }
    public static IntPtr[] Windows(int pid) {
        var a = new List<IntPtr>();
        EnumWindows(delegate(IntPtr h, IntPtr d) { uint p; GetWindowThreadProcessId(h, out p); if (p == (uint)pid) a.Add(h); return true; }, IntPtr.Zero);
        return a.ToArray();
    }
    public static IntPtr[] Children(IntPtr root) {
        var a = new List<IntPtr>();
        EnumChildWindows(root, delegate(IntPtr h, IntPtr d) { a.Add(h); return true; }, IntPtr.Zero);
        return a.ToArray();
    }
    public static string Text(IntPtr h) { var b = new StringBuilder(8192); GetWindowText(h, b, b.Capacity); return b.ToString(); }
    public static string Class(IntPtr h) { var b = new StringBuilder(256); GetClassName(h, b, b.Capacity); return b.ToString(); }
    public static PageInfo[] VisiblePages(IntPtr root) {
        var pages = new List<PageInfo>();
        foreach (var child in Children(root)) {
            string parentClass = Class(GetParent(child));
            if (Class(child) != "TTabSheet" && parentClass.IndexOf("TabControl", StringComparison.OrdinalIgnoreCase) < 0) continue;
            if (IsWindowVisible(child)) pages.Add(new PageInfo { Handle = child, Caption = Text(child) });
        }
        return pages.ToArray();
    }
    public static bool HasBounds(IntPtr h) { Rect r; return GetWindowRect(h, out r) && r.Right - r.Left > 100 && r.Bottom - r.Top > 80; }
    public static string DialogText(IntPtr h) {
        var text = new List<string>();
        text.Add(Text(h));
        foreach (var child in Children(h)) if (IsWindowVisible(child)) text.Add(Text(child));
        // Delphi TLabel is a graphic control without an HWND; read its accessible name.
        var labels = AutomationElement.FromHandle(h).FindAll(TreeScope.Descendants,
            new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.Text));
        foreach (AutomationElement label in labels) if (!label.Current.IsOffscreen) text.Add(label.Current.Name);
        return String.Join(" ", text.ToArray());
    }
    static void Check(IntPtr h, int pid) {
        uint p; GetWindowThreadProcessId(h, out p);
        if (p != (uint)pid || !IsWindowVisible(h) || !IsWindowEnabled(h))
            throw new InvalidOperationException("The target control is unavailable or belongs to another process.");
    }
    static void Post(IntPtr h, uint m, IntPtr w, IntPtr l) {
        if (!PostMessage(h, m, w, l)) throw new System.ComponentModel.Win32Exception();
    }
    static IntPtr Send(IntPtr h, uint m, IntPtr w) {
        IntPtr result;
        if (SendMessageTimeout(h, m, w, IntPtr.Zero, 2, 500, out result) == IntPtr.Zero)
            throw new System.ComponentModel.Win32Exception();
        return result;
    }
    public static void Click(IntPtr h, IntPtr dialog, int pid) {
        Check(h, pid);
        Check(dialog, pid);
        if (Class(dialog) == "#32770" && GetParent(h) == dialog)
            Post(dialog, 0x0111, new IntPtr(GetDlgCtrlID(h) & 0xffff), h);
        else Post(h, 0x00F5, IntPtr.Zero, IntPtr.Zero);
    }
    public static void OpenWizard(IntPtr root, int pid, string caption) {
        Check(root, pid);
        var element = AutomationElement.FromHandle(root);
        var tabs = element.FindAll(TreeScope.Descendants, new AndCondition(
            new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.TabItem),
            new PropertyCondition(AutomationElement.NameProperty, caption)));
        if (tabs.Count != 1) throw new InvalidOperationException("Configuration wizard tab is missing or ambiguous.");
        // Resolve the actual native page control: Delphi exposes tab items as siblings
        // of the page control in UIA, so the UIA parent HWND is not a reliable host.
        var tab = tabs[0]; var r = tab.Current.BoundingRectangle;
        if (r.IsEmpty || r.Width <= 0 || r.Height <= 0) throw new InvalidOperationException("Wizard tab has no accessible bounds.");
        var p = new Point { X = (int)(r.Left + r.Width / 2), Y = (int)(r.Top + r.Height / 2) };
        var hosts = new List<IntPtr>();
        foreach (var child in Children(root)) {
            if (!IsWindowVisible(child) || Class(child).IndexOf("TabControl", StringComparison.OrdinalIgnoreCase) < 0 && Class(child) != "TPageControl") continue;
            Rect bounds;
            if (GetWindowRect(child, out bounds) && p.X >= bounds.Left && p.X < bounds.Right && p.Y >= bounds.Top && p.Y < bounds.Bottom) hosts.Add(child);
        }
        if (hosts.Count != 1) throw new InvalidOperationException("Wizard tab native host is missing or ambiguous.");
        var h = hosts[0]; Check(h, pid);
        Rect hostBounds; GetWindowRect(h, out hostBounds);
        var siblings = element.FindAll(TreeScope.Descendants,
            new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.TabItem));
        var names = new List<string>();
        foreach (AutomationElement sibling in siblings) {
            var b = sibling.Current.BoundingRectangle;
            if (!b.IsEmpty && b.Left >= hostBounds.Left && b.Right <= hostBounds.Right && Math.Abs(b.Top - r.Top) < 2)
                names.Add(sibling.Current.Name);
        }
        int index = names.IndexOf(caption);
        if (index < 0 || Send(h, 0x1304, IntPtr.Zero).ToInt32() != names.Count)
            throw new InvalidOperationException("Native tab order cannot be verified.");
        // Restore native selection to the visible VCL sheet before requesting a change.
        // UIA SelectionItem.Select can otherwise leave native selection and VCL out of sync.
        foreach (var child in Children(h)) {
            if (GetParent(child) != h || !IsWindowVisible(child)) continue;
            int visible = names.IndexOf(Text(child));
            if (visible >= 0) { Send(h, 0x130C, new IntPtr(visible)); break; }
        }
        Post(h, 0x1330, new IntPtr(index), IntPtr.Zero); // TCM_SETCURFOCUS emits TCN_SELCHANGE.
    }
}
'@
    $matching = @(
        foreach ($candidate in [Diagnostics.Process]::GetProcessesByName([IO.Path]::GetFileNameWithoutExtension($target))) {
            if (-not $candidate.HasExited -and [BlueConfigurationUi]::ProcessPath($candidate.Id) -ieq $target) { $candidate }
        }
    )
    if ($matching.Count -ne 1) { throw "Expected exactly one already running controller at this path; found $($matching.Count). No process was started." }
    $controller = $matching[0]
    if ($ControllerPid -gt 0 -and $controller.Id -ne $ControllerPid) { throw 'The prepared GameCenter process changed; configuration was not started.' }
    $null = $controller.Handle # Keep the original process identity alive throughout this invocation.
    $result.controllerPid = $controller.Id
    $mutex = New-Object Threading.Mutex($false, ('Local\AutoPy-GameCenterConfiguration-' + $controller.Id))
    try { $locked = $mutex.WaitOne(0) } catch [Threading.AbandonedMutexException] { $locked = $true }
    if (-not $locked) { throw 'This controller already has an active configuration operation.' }
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $lastStepObservation = 'No wizard page sampled yet.'
    function Check-Deadline {
        if ($controller.HasExited) { throw 'GameCenter exited before configuration completed.' }
        if ($clock.Elapsed.TotalSeconds -ge $TimeoutSeconds) {
            $script:code = 4
            throw "Configuration timed out at stage $($result.stage). $script:lastStepObservation No action will be retried automatically."
        }
    }
    function Normalize([string]$value) { return ($value.Replace('&', '') -replace '\s|\([A-Za-z]\)|\uFF08[A-Za-z]\uFF09', '') }
    function Visible-Children([IntPtr]$root) {
        @([BlueConfigurationUi]::Children($root) | Where-Object { [BlueConfigurationUi]::IsWindowVisible($_) })
    }
    function Buttons([IntPtr]$root, [string]$pattern) {
        @(Visible-Children $root | Where-Object {
            [BlueConfigurationUi]::Class($_) -match '(?i)(Button|BitBtn)' -and
            (Normalize ([BlueConfigurationUi]::Text($_))) -match $pattern -and
            [BlueConfigurationUi]::IsWindowEnabled($_)
        })
    }
    function Dialogs {
        @([BlueConfigurationUi]::Windows($controller.Id) | Where-Object {
            [BlueConfigurationUi]::IsWindowVisible($_) -and [BlueConfigurationUi]::IsWindowEnabled($_) -and
            ([BlueConfigurationUi]::Class($_) -match '^(#32770|TMessageForm)$' -or
             (Normalize ([BlueConfigurationUi]::Text($_))) -match '^(\u63d0\u793a\u4fe1\u606f|\u63d0\u793a|\u4fe1\u606f|\u786e\u8ba4|Information|Confirm|Confirmation)$')
        })
    }
    $roots = @([BlueConfigurationUi]::Windows($controller.Id) | Where-Object {
        [BlueConfigurationUi]::IsWindowVisible($_) -and
        [BlueConfigurationUi]::HasBounds($_) -and
        [BlueConfigurationUi]::Class($_) -notmatch '^(#32770|TMessageForm)$' -and
        (Normalize ([BlueConfigurationUi]::Text($_))) -match '(BLUE.*\u63a7\u5236\u53f0|\u670d\u52a1\u5668\u63a7\u5236\u53f0|GameCenter)'
        # The hidden Delphi application window is excluded by IsWindowVisible.
    })
    if ($roots.Count -ne 1 -or @(Dialogs).Count -ne 0 -or -not [BlueConfigurationUi]::IsWindowEnabled($roots[0])) {
        throw 'Controller main window is missing/ambiguous or blocked by an existing dialog.'
    }
    $root = $roots[0]
    $stepPatterns = @(
        '\u7b2c[\u4e001]\u6b65.*\u57fa\u672c\u8bbe\u7f6e',
        '\u7b2c[\u4e8c2]\u6b65.*\u767b[\u9646\u5f55]\u524d\u7f6e\u670d\u52a1\u5668',
        '\u7b2c[\u4e093]\u6b65.*\u89d2\u8272\u524d\u7f6e\u670d\u52a1\u5668',
        '\u7b2c[\u56db4]\u6b65.*\u6570\u636e\u5f15\u64ce\u524d\u7f6e\u670d\u52a1\u5668',
        '\u7b2c[\u4e945]\u6b65.*[\u8d26\u5e10]\u53f7\u767b[\u9646\u5f55]\u670d\u52a1\u5668',
        '\u7b2c[\u516d6]\u6b65.*\u6570\u636e\u5e93\u670d\u52a1\u5668',
        '\u7b2c[\u4e037]\u6b65.*\u6e38\u620f\u65e5\u5fd7\u670d\u52a1\u5668',
        '\u7b2c[\u516b8]\u6b65.*[\u9632\u53cd]\u5916\u6302\u6570\u636e\u5f15\u64ce',
        '\u7b2c[\u4e5d9]\u6b65.*\u4fdd[\u5b58\u6301]\u914d\u7f6e'
    )
    function Step-Snapshot {
        # Only native page containers identify a step. Labels, history/edit fields and
        # tooltips can contain other step names without representing the active page.
        $found = @()
        foreach ($page in [BlueConfigurationUi]::VisiblePages($root)) {
            $caption = (Normalize $page.Caption) -replace '[()\uFF08\uFF09]', ''
            for ($index = 0; $index -lt $stepPatterns.Count; ++$index) {
                if ($caption -match ('^' + $stepPatterns[$index] + '$')) {
                    $found += [pscustomobject]@{ Index = $index; Page = $page.Handle; Caption = $caption }
                }
            }
        }
        $script:lastStepObservation = 'Visible step pages: ' + (($found | ForEach-Object { "$($_.Page):$($_.Caption)" }) -join '; ')
        return $found
    }
    function Wait-Step([int]$expected = -1, [int]$previous = -1) {
        $stable = [Diagnostics.Stopwatch]::StartNew()
        $identity = ''
        while ($true) {
            Check-Deadline
            if (@(Dialogs).Count -gt 0) { throw 'Unexpected dialog during wizard navigation; left untouched.' }
            $snapshot = @(Step-Snapshot)
            if ($snapshot.Count -eq 1) {
                $page = $snapshot[0]
                $currentIdentity = $page.Page.ToString() + ':' + $page.Index
                if ($currentIdentity -cne $identity) {
                    $identity = $currentIdentity
                    $stable.Restart()
                } elseif ($stable.ElapsedMilliseconds -ge 80) {
                    if ($expected -lt 0 -or $page.Index -eq $expected) { return $page }
                    if ($page.Index -ne $previous) { throw "Unexpected wizard step $($page.Index + 1); expected $($expected + 1)." }
                }
            } else {
                # VCL can show the incoming page before hiding the outgoing page. A
                # snapshot can also span that change. Wait; never click an ambiguous page.
                $identity = ''
                $stable.Restart()
            }
            Start-Sleep -Milliseconds 40
        }
    }
    function Click-Step($page, [string]$pattern) {
        # Recheck the exact page immediately before dispatch, and limit button lookup
        # to that page rather than collecting buttons from the whole controller.
        $snapshot = @(Step-Snapshot)
        if ($snapshot.Count -ne 1 -or $snapshot[0].Page -ne $page.Page -or $snapshot[0].Index -ne $page.Index) {
            $page = Wait-Step $page.Index
        }
        $buttons = @(Buttons $page.Page $pattern)
        if ($buttons.Count -ne 1) { throw "Expected one enabled wizard button at step $($page.Index + 1); found $($buttons.Count)." }
        [BlueConfigurationUi]::Click($buttons[0], $page.Page, $controller.Id)
    }
    $result.stage = 'open_wizard'
    if (@(Step-Snapshot).Count -eq 0) {
        [BlueConfigurationUi]::OpenWizard($root, $controller.Id, [regex]::Unescape('\u914d\u7f6e\u5411\u5bfc'))
    }
    $page = Wait-Step
    # Explicit/manual retries can start on the final page left by the previous run.
    # Navigate back with verified transitions before beginning the requested sequence.
    while ($page.Index -gt 0) {
        $result.stage = 'return_to_step_' + $page.Index
        Click-Step $page '^\u4e0a\u4e00\u6b65$'
        $page = Wait-Step ($page.Index - 1) $page.Index
    }
    for ($step = 0; $step -lt 9; ++$step) {
        $result.stage = 'step_' + ($step + 1)
        $page = Wait-Step $step ($step - 1)
        $pattern = if ($step -lt 8) { '^\u4e0b\u4e00\u6b65$' } else { '^\u4fdd[\u5b58\u6301]$' }
        Click-Step $page $pattern
        # Each action is dispatched exactly once; the next loop waits for its resulting page.
        if ($step -lt 8) { $result.completedSteps = $step + 1 }
    }
    $previousDialog = ''
    for ($confirmation = 0; $confirmation -lt 3; ++$confirmation) {
        $result.stage = 'confirmation_' + ($confirmation + 1)
        $pattern = if ($confirmation -eq 1) { '^(\u662f|Yes)$' } else { '^(\u786e\u5b9a|OK)$' }
        while ($true) {
            Check-Deadline
            $dialogs = @(Dialogs)
            if ($dialogs.Count -gt 1) { throw 'Multiple enabled confirmation dialogs; refusing ambiguous confirmation.' }
            if ($dialogs.Count -eq 1) {
                $dialog = $dialogs[0]
                $buttonNames = @(Visible-Children $dialog | Where-Object {
                    [BlueConfigurationUi]::Class($_) -match '(?i)(Button|BitBtn)'
                } | ForEach-Object { Normalize ([BlueConfigurationUi]::Text($_)) } | Sort-Object)
                if ($buttonNames.Count -eq 0) { Start-Sleep -Milliseconds 100; continue }
                # Accessibility text can change while a dialog animates out. Base identity
                # on HWND and native button captions, which also handles reused HWNDs.
                $signature = $dialog.ToString() + ':' + ($buttonNames -join '|')
                if ($signature -cne $previousDialog) {
                    $text = [BlueConfigurationUi]::DialogText($dialog)
                    if ($text -match '(\u9519\u8bef|\u5931\u8d25|\u5f02\u5e38|\berror\b|\bfailed\b|\bfailure\b|\bexception\b)') { throw ('GameCenter reported an error: ' + $text) }
                    $buttons = @(Buttons $dialog $pattern)
                    if ($buttons.Count -ne 1) { throw ('Unexpected confirmation button sequence: ' + $text) }
                    [BlueConfigurationUi]::Click($buttons[0], $dialog, $controller.Id)
                    $previousDialog = $signature
                    $result.confirmedDialogs = $confirmation + 1
                    break
                }
            } else { $previousDialog = '' }
            Start-Sleep -Milliseconds 100
        }
    }
    $result.stage = 'verify_completion'
    $stable = [Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        Check-Deadline
        if (@(Dialogs).Count -eq 0 -and [BlueConfigurationUi]::IsWindowEnabled($root) -and [BlueConfigurationUi]::IsWindowVisible($root)) {
            if ($stable.ElapsedMilliseconds -ge 500) { break }
        } else { $stable.Restart() }
        Start-Sleep -Milliseconds 100
    }
    $result.completedSteps = 9
    $result.configurationVerified = $true
    $result.verification = 'wizard_completed'
    $result.stage = 'complete'
    $result.message = 'Configuration wizard completed: eight Next actions, Save, OK, Yes, OK; controller is enabled.'
    $code = 0
} catch {
    $result.message = $_.Exception.Message
} finally {
    if ($locked) { $mutex.ReleaseMutex() }
    if ($mutex) { $mutex.Dispose() }
}
$result.exitCode = $code
$result.success = ($code -eq 0)
$json = $result | ConvertTo-Json -Compress
[regex]::Replace($json, '[^\x00-\x7f]', { param($m) '\u{0:x4}' -f [int][char]$m.Value[0] })
exit $code
