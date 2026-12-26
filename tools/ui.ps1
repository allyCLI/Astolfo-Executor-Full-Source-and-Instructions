#Requires -Version 5.1
<#
.SYNOPSIS
    Tiny Win32 driver for the Roblox player window: activate, screenshot, click, key.

.DESCRIPTION
    Used by the automated join tests. All coordinates are screen coordinates.
    Screenshots are written next to the run artifacts so they can be inspected.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('activate', 'shot', 'click', 'key', 'info')]
    [string]$Action,
    [Alias('Pid')][int]$ProcId,
    [string]$Out,
    [int]$X,
    [int]$Y,
    [string]$Keys = '{ESC}'
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

if (-not ('UiWin32' -as [type]))
{
    Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class UiWin32
{
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left, Top, Right, Bottom; }

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
    [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint attach, uint attachTo, bool attachFlag);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hwnd, int cmd);

    [DllImport("user32.dll")] public static extern void SwitchToThisWindow(IntPtr hwnd, bool altTab);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hwnd, IntPtr after, int x, int y, int cx, int cy, uint flags);

    public static void ForceForeground(IntPtr hwnd)
    {
        if (IsIconic(hwnd)) ShowWindow(hwnd, 9);
        IntPtr fg = GetForegroundWindow();
        uint fgThread = 0;
        if (fg != IntPtr.Zero) GetWindowThreadProcessId(fg, out fgThread);
        uint me = GetCurrentThreadId();
        bool attached = fgThread != 0 && fgThread != me && AttachThreadInput(me, fgThread, true);
        SetWindowPos(hwnd, new IntPtr(-1), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0040);
        SwitchToThisWindow(hwnd, false);
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        if (attached) AttachThreadInput(me, fgThread, false);
    }
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, IntPtr extra);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();

    public static IntPtr LargestWindow(int pid)
    {
        IntPtr best = IntPtr.Zero;
        long bestArea = 0;
        EnumWindows((hwnd, lparam) =>
        {
            uint owner;
            GetWindowThreadProcessId(hwnd, out owner);
            if (owner != (uint)pid || !IsWindowVisible(hwnd))
                return true;
            RECT r;
            if (!GetWindowRect(hwnd, out r))
                return true;
            long area = (long)(r.Right - r.Left) * (r.Bottom - r.Top);
            if (area > bestArea) { bestArea = area; best = hwnd; }
            return true;
        }, IntPtr.Zero);
        return best;
    }

    public static int[] WindowRect(IntPtr hwnd)
    {
        RECT r;
        if (!GetWindowRect(hwnd, out r)) return new int[] { 0, 0, 0, 0 };
        return new int[] { r.Left, r.Top, r.Right - r.Left, r.Bottom - r.Top };
    }
}
"@
}

try { [UiWin32]::SetProcessDPIAware() | Out-Null } catch { }

if (-not $ProcId) { throw 'pass -Pid' }
$hwnd = [UiWin32]::LargestWindow($ProcId)
if ($hwnd -eq [IntPtr]::Zero) { throw "no visible window for pid $ProcId" }

switch ($Action)
{
    'info'
    {
        $r = [UiWin32]::WindowRect($hwnd)
        [pscustomobject]@{ Pid = $ProcId; Hwnd = ('0x{0:X}' -f $hwnd.ToInt64()); Left = $r[0]; Top = $r[1]; Width = $r[2]; Height = $r[3] } |
            Format-List | Out-String -Width 120
    }
    'activate'
    {
        [UiWin32]::ForceForeground($hwnd)
        Start-Sleep -Milliseconds 400
        'activated'
    }
    'shot'
    {
        if (-not $Out) { $Out = Join-Path $env:TEMP ('shot-' + (Get-Date -Format 'HHmmss') + '.png') }
        [UiWin32]::ForceForeground($hwnd)
        Start-Sleep -Milliseconds 300
        $r = [UiWin32]::WindowRect($hwnd)
        $bmp = New-Object System.Drawing.Bitmap($r[2], $r[3])
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $g.CopyFromScreen($r[0], $r[1], 0, 0, $bmp.Size)
        $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
        $Out
    }
    'click'
    {
        [UiWin32]::ForceForeground($hwnd)
        Start-Sleep -Milliseconds 200
        [UiWin32]::SetCursorPos($X, $Y) | Out-Null
        Start-Sleep -Milliseconds 120
        [UiWin32]::mouse_event(0x0002, 0, 0, 0, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 60
        [UiWin32]::mouse_event(0x0004, 0, 0, 0, [IntPtr]::Zero)
        "clicked $X,$Y"
    }
    'key'
    {
        [UiWin32]::ForceForeground($hwnd)
        Start-Sleep -Milliseconds 250
        [System.Windows.Forms.SendKeys]::SendWait($Keys)
        "sent $Keys"
    }
}







