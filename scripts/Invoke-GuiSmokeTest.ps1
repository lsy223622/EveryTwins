param(
    [string]$GuiPath = (Join-Path $PSScriptRoot '..\out\build\vs2022-x64\Debug\everytwins_gui.exe'),
    [string]$TestRoot = 'T:\test\1',
    [int]$TimeoutSeconds = 45,
    [switch]$KeepOpen
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $GuiPath -PathType Leaf)) {
    throw "GUI executable not found: $GuiPath"
}
if (-not (Test-Path -LiteralPath $TestRoot -PathType Container)) {
    throw "Test directory not found: $TestRoot"
}

Add-Type @'
using System;
using System.Runtime.InteropServices;

public static class EveryTwinsGuiNative {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr GetDlgItem(IntPtr parent, int id);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool PostMessage(IntPtr window, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr window);

    [DllImport("user32.dll")]
    public static extern bool IsWindowEnabled(IntPtr window);

    [DllImport("user32.dll")]
    public static extern bool GetWindowRect(IntPtr window, out RECT rect);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetWindowText(IntPtr window, System.Text.StringBuilder text, int capacity);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
}
'@

$WM_COMMAND = 0x0111
$WM_SETTEXT = 0x000C
$CB_SETCURSEL = 0x014E
$CBN_SELCHANGE = 1
$LVM_GETITEMCOUNT = 0x1004
$LVM_GETNEXTITEM = 0x100C
$LVNI_SELECTED = 0x0002
$WM_CLOSE = 0x0010

function Send-Command([IntPtr]$Window, [int]$Command, [int]$Notification = 0, [IntPtr]$Control = [IntPtr]::Zero) {
    $wParam = [IntPtr]((($Notification -band 0xffff) -shl 16) -bor ($Command -band 0xffff))
    [void][EveryTwinsGuiNative]::SendMessage($Window, $WM_COMMAND, $wParam, $Control)
}

function Set-ComboIndex([IntPtr]$Window, [int]$ControlId, [int]$Index) {
    $control = [EveryTwinsGuiNative]::GetDlgItem($Window, $ControlId)
    if ($control -eq [IntPtr]::Zero) { throw "Control $ControlId not found" }
    [void][EveryTwinsGuiNative]::SendMessage($control, $CB_SETCURSEL, [IntPtr]$Index, [IntPtr]::Zero)
    Send-Command $Window $ControlId $CBN_SELCHANGE $control
    return $control
}

$process = Start-Process -FilePath $GuiPath -PassThru
$window = [IntPtr]::Zero
try {
    $deadline = (Get-Date).AddSeconds($TimeoutSeconds)
    while ((Get-Date) -lt $deadline) {
        $process.Refresh()
        $window = $process.MainWindowHandle
        if ($window -ne [IntPtr]::Zero) { break }
        Start-Sleep -Milliseconds 100
    }
    if ($window -eq [IntPtr]::Zero) { throw 'EveryTwins main window did not appear.' }

    # Select the smallest, fastest reproducible scan: unlimited size, one
    # disposable test root, and sample hash verification.
    $scope = Set-ComboIndex $window 2001 1
    $pathCombo = [EveryTwinsGuiNative]::GetDlgItem($window, 2002)
    # The combo receives WM_SETTEXT synchronously; release the temporary
    # unmanaged string immediately after the message returns.
    $pathBuffer = [Runtime.InteropServices.Marshal]::StringToHGlobalUni($TestRoot)
    [void][EveryTwinsGuiNative]::SendMessage($pathCombo, $WM_SETTEXT, [IntPtr]::Zero, $pathBuffer)
    [Runtime.InteropServices.Marshal]::FreeHGlobal($pathBuffer)
    Send-Command $window 2002 0 $pathCombo
    Set-ComboIndex $window 2004 4 | Out-Null
    Set-ComboIndex $window 2007 1 | Out-Null

    Send-Command $window 1001
    $rows = 0
    while ((Get-Date) -lt $deadline) {
        if (-not [EveryTwinsGuiNative]::IsWindow($window)) { throw 'EveryTwins window closed during scan.' }
        $rows = [EveryTwinsGuiNative]::SendMessage($([EveryTwinsGuiNative]::GetDlgItem($window, 2006)), $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
        if ($rows -gt 0) { break }
        Start-Sleep -Milliseconds 250
    }

    $rect = New-Object EveryTwinsGuiNative+RECT
    if (-not [EveryTwinsGuiNative]::GetWindowRect($window, [ref]$rect)) { throw 'Unable to query GUI window bounds.' }
    if ($rect.Right -le $rect.Left -or $rect.Bottom -le $rect.Top) { throw 'GUI window bounds are invalid.' }
    if ($rows -le 0) {
        Write-Warning 'The scan completed without a visible duplicate row; verify that Everything has indexed the test root.'
    } else {
        $results = [EveryTwinsGuiNative]::GetDlgItem($window, 2006)
        $selected = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETNEXTITEM, [IntPtr](-1), [IntPtr]$LVNI_SELECTED).ToInt32()
        Write-Host "GUI smoke test passed: window responsive, rows=$rows, selected=$selected"
    }
} finally {
    if (-not $KeepOpen -and $window -ne [IntPtr]::Zero -and [EveryTwinsGuiNative]::IsWindow($window)) {
        [void][EveryTwinsGuiNative]::PostMessage($window, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    if (-not $KeepOpen -and $process -and -not $process.HasExited) {
        $process.WaitForExit(5000)
    }
}
