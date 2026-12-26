param(
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9_-]+$')][string]$Name,
    [string]$Root=(Resolve-Path "$PSScriptRoot/../../../..").Path
)
$ErrorActionPreference='Stop'
$run=Join-Path $Root "logs/wowunreal-hud/$Name"
if(Test-Path -LiteralPath $run){throw "Capture already exists at $run"}
if(Get-Process -Name WowUnreal,UnrealEditor,UnrealEditor-Cmd -ErrorAction SilentlyContinue){throw 'Another client or editor is running'}
$exe=(Get-Item -LiteralPath (Join-Path $Root 'runtime/client-wowunreal/WowUnreal/Binaries/Win64/WowUnreal.exe')).FullName
$scenario=Get-Content -Raw -LiteralPath "$PSScriptRoot/IsolatedInteractions/display-resize-lock-offline.json" | ConvertFrom-Json

if(-not ('IdleWowResizeWindow' -as [type])){
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class IdleWowResizeWindow
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] private static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")] private static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] private static extern bool GetClientRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool SetWindowPos(IntPtr window, IntPtr after, int x, int y, int width, int height, uint flags);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern IntPtr SendMessageTimeoutW(IntPtr window, uint message, UIntPtr wparam, IntPtr lparam,
        uint flags, uint milliseconds, out UIntPtr result);
    [DllImport("user32.dll")]
    private static extern IntPtr SetThreadDpiAwarenessContext(IntPtr context);

    private delegate bool EnumWindowProc(IntPtr window, IntPtr param);
    [DllImport("user32.dll")] private static extern bool EnumThreadWindows(uint tid, EnumWindowProc callback, IntPtr param);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)]
    private static extern int GetClassName(IntPtr window, System.Text.StringBuilder name, int capacity);

    // A hidden test window need not have a Process.MainWindowHandle.
    public static IntPtr GameWindow(System.Diagnostics.Process client)
    {
        IntPtr found = IntPtr.Zero;
        foreach (System.Diagnostics.ProcessThread thread in client.Threads) {
            EnumThreadWindows((uint)thread.Id, (candidate, _) => {
                uint owner;
                if (GetWindowThreadProcessId(candidate, out owner) == 0 || owner != client.Id) return true;
                var name = new System.Text.StringBuilder(128);
                Rect rect;
                if (GetClassName(candidate, name, name.Capacity) > 0 && name.ToString() == "UnrealWindow" &&
                    GetClientRect(candidate, out rect) && rect.Right >= 640 && rect.Bottom >= 360) {
                    found = candidate;
                    return false;
                }
                return true;
            }, IntPtr.Zero);
            if (found != IntPtr.Zero) break;
        }
        return found;
    }

    private static void RequireOwner(IntPtr window, uint pid)
    {
        uint owner;
        if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out owner) == 0 || owner != pid)
            throw new InvalidOperationException("The window is not owned by the launched client.");
    }

    public static int[] SizingHits(IntPtr window, uint pid)
    {
        IntPtr previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            RequireOwner(window, pid);
            Rect rect;
            if (!GetWindowRect(window, out rect)) throw new InvalidOperationException("Cannot read the client window bounds.");
            int sizing = 0;
            int border = 0;
            for (int offset = 1; offset <= 16; ++offset) {
                int x = rect.Right - offset;
                int y = rect.Bottom - offset;
                int coordinates = (x & 65535) | ((y & 65535) << 16);
                UIntPtr result;
                if (SendMessageTimeoutW(window, 0x0084, UIntPtr.Zero, new IntPtr(coordinates), 2, 1000, out result) == IntPtr.Zero)
                    throw new Win32Exception(Marshal.GetLastWin32Error());
                ulong hit = result.ToUInt64();
                if (hit == 4 || (hit >= 10 && hit <= 17)) ++sizing;
                if (hit == 18) ++border;
            }
            return new[] { sizing, border };
        } finally {
            if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous);
        }
    }

    public static void SizeClient(IntPtr window, uint pid, int width, int height)
    {
        IntPtr previous = SetThreadDpiAwarenessContext(new IntPtr(-4));
        try {
            RequireOwner(window, pid);
            Rect outer, client;
            if (!GetWindowRect(window, out outer) || !GetClientRect(window, out client))
                throw new InvalidOperationException("Cannot read the client window bounds.");
            int insetWidth = (outer.Right - outer.Left) - (client.Right - client.Left);
            int insetHeight = (outer.Bottom - outer.Top) - (client.Bottom - client.Top);
            if (!SetWindowPos(window, IntPtr.Zero, 0, 0, width + insetWidth, height + insetHeight, 0x4016))
                throw new Win32Exception(Marshal.GetLastWin32Error());
        } finally {
            if (previous != IntPtr.Zero) SetThreadDpiAwarenessContext(previous);
        }
    }
}
'@
}

New-Item -ItemType Directory -Path $run | Out-Null
$scenario | Add-Member -NotePropertyName output -NotePropertyValue $run
$scenario | ConvertTo-Json -Depth 8 | Set-Content -Encoding UTF8 -LiteralPath "$run/steps.json"
$arguments=@('/Game/Maps/WowWorld?game=/Script/WowUnreal.WowViewerGameMode','-testscene=ui','-offlinefixture=dwarf-warrior',
    "-wowdata=`"$Root/runtime/client-enUS-3.3.5a/Data`"","-gameplayprobe=`"$run/steps.json`"",
    "-UserDir=`"$run/user`"","-abslog=`"$run/client.log`"",'-windowed','-ResX=1280','-ResY=900','-nosplash','-nosound','-unattended','-forcelogflush')
$client=Start-Process -FilePath $exe -ArgumentList $arguments -WindowStyle Hidden -PassThru
function Wait-ResizePhase([string]$Phase){
    $timer=[Diagnostics.Stopwatch]::StartNew()
    while($timer.Elapsed.TotalSeconds -lt 50){
        if($client.HasExited){throw "Client exited before phase $Phase. See $run"}
        if((Test-Path -LiteralPath "$run/client.log") -and (Select-String -Quiet -SimpleMatch "RESIZE_QA $Phase" -LiteralPath "$run/client.log")){
            $client.Refresh()
            $handle=[IdleWowResizeWindow]::GameWindow($client)
            if($handle -ne [IntPtr]::Zero){return $handle}
        }
        Start-Sleep -Milliseconds 100
    }
    throw "Timeout waiting for phase $Phase. See $run"
}
try {
    $results=foreach($phase in @('unlocked','locked','reloaded','restored')){
        $window=Wait-ResizePhase $phase
        $hits=[IdleWowResizeWindow]::SizingHits($window,[uint32]$client.Id)
        $locked=$phase -in @('locked','reloaded')
        if(($locked -and ($hits[0] -ne 0 -or $hits[1] -eq 0)) -or (!$locked -and $hits[0] -eq 0)){
            throw "Unexpected sizing hits in phase $phase ($($hits -join ',')). See $run"
        }
        $width=if($phase -eq 'restored'){1280}else{1440}
        $height=if($phase -eq 'restored'){720}else{900}
        [IdleWowResizeWindow]::SizeClient($window,[uint32]$client.Id,$width,$height)
        [ordered]@{phase=$phase;sizingHits=$hits[0];borderHits=$hits[1];width=$width;height=$height}
    }
    $results | ConvertTo-Json | Set-Content -Encoding UTF8 -LiteralPath "$run/window-checks.json"
    if(!$client.WaitForExit(45000) -or $client.ExitCode -ne 0){throw "Display resize probe failed. See $run"}
    $result=Get-Content -Raw -LiteralPath "$run/probe.json" | ConvertFrom-Json
    if(!$result.passed -or $result.completedSteps -ne $scenario.steps.Count){throw "Incomplete display resize probe. See $run"}
    Get-Item -LiteralPath "$run/probe.json","$run/window-checks.json","$run/01-window-restored.png"
}
finally {
    if(!$client.HasExited){$client.Kill(); $client.WaitForExit()}
    $client.Dispose()
}
