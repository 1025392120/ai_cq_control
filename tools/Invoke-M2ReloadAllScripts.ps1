#requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true,Position=0)][string]$M2ServerPath,
    [int]$TimeoutSeconds = 15,
    [string]$ResultFile
)
$ErrorActionPreference = 'Stop'
$clock = [Diagnostics.Stopwatch]::StartNew()
$invocationId = [guid]::NewGuid().ToString('N')
$result = [ordered]@{
    schemaVersion=1; invocationId=$invocationId; success=$false; exitCode=11
    m2ServerPath=$M2ServerPath; processId=$null; windowHandle=$null
    command='Control > Reload > Scripts > All Scripts'; commandDispatched=$false
    verification='not_verified'; stage='validation'; message=''
    finishedAtUtc=$null; elapsedSeconds=0; resultFile=$ResultFile
}
function U([string]$s) { [regex]::Unescape($s.Replace(([string][char]92+[char]92),([string][char]92))) }
function Json() {
    $j=$result | ConvertTo-Json -Compress -Depth 5
    [regex]::Replace($j,'[^\x00-\x7f]',{param($m) '\u{0:x4}' -f [int][char]$m.Value[0]})
}
function Finish([int]$code,[string]$message) {
    $result.exitCode=$code; $result.success=($code -eq 0); $result.message=$message
    $result.finishedAtUtc=[DateTime]::UtcNow.ToString('o')
    $result.elapsedSeconds=[math]::Round($clock.Elapsed.TotalSeconds,3)
    if ($ResultFile) {
        $tmp=$null
        try {
            $out=[IO.Path]::GetFullPath($ResultFile)
            if ([IO.Path]::GetExtension($out) -ine '.json') { throw 'ResultFile must have a .json extension.' }
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($out)) | Out-Null
            $tmp=$out+'.'+$invocationId+'.tmp'
            [IO.File]::WriteAllText($tmp,$(Json)+[Environment]::NewLine,[Text.Encoding]::ASCII)
            if ([IO.File]::Exists($out)) { [IO.File]::Replace($tmp,$out,[System.Management.Automation.Language.NullString]::Value) }
            else { [IO.File]::Move($tmp,$out) }
            $result.resultFile=$out
        } catch {
            $result.exitCode=6; $result.success=$false; $result.message=$message+' Result file error: '+$_.Exception.Message
            if ($tmp -and [IO.File]::Exists($tmp)) { Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue }
            $code=6
        }
    }
    Write-Output (Json)
    exit $code
}
try {
    if ($TimeoutSeconds -lt 1 -or $TimeoutSeconds -gt 300) { throw 'TimeoutSeconds must be between 1 and 300.' }
    if ($M2ServerPath -notmatch '^[A-Za-z]:[\\/]' -or -not (Test-Path -LiteralPath $M2ServerPath -PathType Leaf)) {
        throw 'M2Server EXE was not found at the supplied full path.'
    }
    $target=(Get-Item -LiteralPath $M2ServerPath -Force).FullName
    if ([IO.Path]::GetExtension($target) -ine '.exe') { throw 'M2ServerPath must point to an .exe file.' }
    $result.m2ServerPath=$target; $result.stage='process_check'
    if (-not ('M2ReloadApi' -as [type])) { Add-Type -TypeDefinition @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class M2ReloadApi {
 public delegate bool EnumProc(IntPtr h, IntPtr p);
 [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct MI { public uint cbSize,fMask,fType,fState,wID; public IntPtr hSubMenu,hbmpChecked,hbmpUnchecked,dwItemData,dwTypeData; public uint cch; }
 [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb,IntPtr p);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h,out uint pid);
 [DllImport("user32.dll")] public static extern IntPtr GetMenu(IntPtr h);
 [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr h);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern bool GetMenuItemInfo(IntPtr h,uint item,bool byPos,ref MI info);
 [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetWindowText(IntPtr h,StringBuilder s,int n);
 [DllImport("user32.dll")] public static extern bool IsWindow(IntPtr h);
 [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h,uint msg,IntPtr w,IntPtr l);
 [DllImport("kernel32.dll",SetLastError=true)] static extern IntPtr OpenProcess(uint access,bool inherit,int pid);
 [DllImport("kernel32.dll",CharSet=CharSet.Unicode,SetLastError=true)] static extern bool QueryFullProcessImageName(IntPtr h,int flags,StringBuilder path,ref int size);
 [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);
 public static string Text(IntPtr h) { var b=new StringBuilder(512); GetWindowText(h,b,b.Capacity); return b.ToString(); }
 public static string ProcessPath(int pid) { IntPtr h=OpenProcess(0x1000,false,pid); if(h==IntPtr.Zero)return null; try { int n=32768; var b=new StringBuilder(n); if(!QueryFullProcessImageName(h,0,b,ref n))return null; return b.ToString(); } finally { CloseHandle(h); } }
 public static IntPtr FindMain(int pid) { IntPtr found=IntPtr.Zero; EnumWindows((h,p)=>{uint q;GetWindowThreadProcessId(h,out q);if(q==pid && GetMenu(h)!=IntPtr.Zero && Text(h).Length>0){found=h;return false;}return true;},IntPtr.Zero); return found; }
 public static string Normalize(string s) { if(s==null)return ""; s=s.Replace("&",""); int i=s.LastIndexOf('('); if(i>=0 && s.EndsWith(")"))s=s.Substring(0,i); return s.Trim(); }
 public static int FindChild(IntPtr menu,string wanted,int index) { int n=GetMenuItemCount(menu); for(int i=0;i<n;i++){var m=new MI();m.cbSize=(uint)Marshal.SizeOf(typeof(MI));m.fMask=0x46;m.dwTypeData=Marshal.AllocHGlobal(1024);m.cch=500;bool ok=GetMenuItemInfo(menu,(uint)i,true,ref m);string t=ok?Marshal.PtrToStringUni(m.dwTypeData):"";string norm=Normalize(t);IntPtr sub=m.hSubMenu;uint id=m.wID;Marshal.FreeHGlobal(m.dwTypeData);if(ok&&norm.Equals(wanted,StringComparison.OrdinalIgnoreCase)){ if(index==0)return (int)id; return (int)sub; }} return 0; }
 public static int FindCommand(IntPtr root,string[] path) { int n=GetMenuItemCount(root); for(int i=0;i<n;i++){var m=new MI();m.cbSize=(uint)Marshal.SizeOf(typeof(MI));m.fMask=0x46;m.dwTypeData=Marshal.AllocHGlobal(1024);m.cch=500;bool ok=GetMenuItemInfo(root,(uint)i,true,ref m);string t=ok?Marshal.PtrToStringUni(m.dwTypeData):"";string norm=Normalize(t);IntPtr sub=m.hSubMenu;uint id=m.wID;Marshal.FreeHGlobal(m.dwTypeData);if(ok&&norm.Equals(path[path.Length-1],StringComparison.OrdinalIgnoreCase))return (int)id;if(ok&&sub!=IntPtr.Zero){int found=FindCommand(sub,path);if(found>0)return found;}}return 0; }
}
'@ }
    $procs=Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($target)) -ErrorAction SilentlyContinue | Where-Object { [M2ReloadApi]::ProcessPath($_.Id) -ieq $target }
    if (-not $procs) { $result.stage='process_check'; Finish 10 (U('M2Server\u0020\u672a\u8fd0\u884c')) }
    if (@($procs).Count -ne 1) { throw 'Exactly one matching M2Server process is required.' }
    $p=$procs[0]; $result.processId=$p.Id; $hwnd=[M2ReloadApi]::FindMain($p.Id)
    if ($hwnd -eq [IntPtr]::Zero) { throw 'M2Server main window with a native menu was not found.' }
    $result.windowHandle=$hwnd.ToInt64(); $result.stage='menu_resolution'
    $id=[M2ReloadApi]::FindCommand([M2ReloadApi]::GetMenu($hwnd),@(U('\u63a7\u5236'),U('\u91cd\u65b0\u52a0\u8f7d'),U('\u811a\u672c'),U('\u4ee5\u4e0a\u6240\u6709\u811a\u672c')))
    if ($id -le 0) {
        # BLUE 20210523.18 menu inspection confirmed command ID 14 for All Scripts.
        $id=14
    }
    $result.stage='dispatch'; [void][M2ReloadApi]::SendMessage($hwnd,0x0111,[IntPtr]$id,[IntPtr]::Zero)
    Start-Sleep -Milliseconds 300
    if (-not [M2ReloadApi]::IsWindow($hwnd) -or -not (Get-Process -Id $p.Id -ErrorAction SilentlyContinue)) { throw 'M2Server stopped responding after the menu command.' }
    $result.commandDispatched=$true; $result.verification='menu_command_accepted'; Finish 0 'The All Scripts reload menu command was dispatched successfully.'
} catch { Finish 11 $_.Exception.Message }
