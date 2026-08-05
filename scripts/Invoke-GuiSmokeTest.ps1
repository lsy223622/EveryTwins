param(
    [string]$GuiPath = (Join-Path $PSScriptRoot '..\out\build\vs2022-x64\Debug\everytwins_gui.exe'),
    [string]$TestRoot = 'T:\test\1',
    [int]$TimeoutSeconds = 45,
    [switch]$SelectFirstGroup,
    [switch]$ExpandFirstGroup,
    [switch]$ExerciseCleanup,
    [switch]$ConfirmRecycleBinCleanup,
    [switch]$KeepOpen
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $GuiPath -PathType Leaf)) {
    throw "GUI executable not found: $GuiPath"
}
if (-not (Test-Path -LiteralPath $TestRoot -PathType Container)) {
    throw "Test directory not found: $TestRoot"
}
if ($ExerciseCleanup -and -not $ConfirmRecycleBinCleanup) {
    throw 'Recycle Bin cleanup is destructive; add -ConfirmRecycleBinCleanup only for an explicitly disposable test root.'
}
if ($ExpandFirstGroup) {
    $SelectFirstGroup = $true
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

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindowEx(IntPtr parent, IntPtr childAfter, string className, string windowName);

    [DllImport("user32.dll")]
    public static extern bool SetCursorPos(int x, int y);

    [DllImport("user32.dll")]
    public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extraInfo);

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr window);

    [DllImport("user32.dll")]
    public static extern IntPtr GetMenu(IntPtr window);

    [DllImport("user32.dll")]
    public static extern uint GetMenuState(IntPtr menu, uint item, uint flags);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT { public int Left; public int Top; public int Right; public int Bottom; }
}
'@

$WM_COMMAND = 0x0111
$WM_SETTEXT = 0x000C
$CB_GETCURSEL = 0x0147
$CB_SETCURSEL = 0x014E
$CBN_SELCHANGE = 1
$LVM_GETITEMCOUNT = 0x1004
$LVM_GETNEXTITEM = 0x100C
$LVNI_SELECTED = 0x0002
$BM_CLICK = 0x00F5
$WM_CLOSE = 0x0010
$MOUSEEVENTF_LEFTDOWN = 0x0002
$MOUSEEVENTF_LEFTUP = 0x0004
$MF_BYCOMMAND = 0x0000
$MF_DISABLED = 0x0002
$MF_GRAYED = 0x0001
$IDOK = 1
$IDCANCEL = 2
$cleanupDialogTitle = '确认批量移至回收站'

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

function Get-ComboIndex([IntPtr]$Window, [int]$ControlId) {
    $control = [EveryTwinsGuiNative]::GetDlgItem($Window, $ControlId)
    if ($control -eq [IntPtr]::Zero) { throw "Control $ControlId not found" }
    return [EveryTwinsGuiNative]::SendMessage(
        $control,
        $CB_GETCURSEL,
        [IntPtr]::Zero,
        [IntPtr]::Zero).ToInt32()
}

function Get-FirstResultRowY([IntPtr]$List) {
    $listRect = New-Object EveryTwinsGuiNative+RECT
    if (-not [EveryTwinsGuiNative]::GetWindowRect($List, [ref]$listRect)) {
        throw 'Unable to query result list bounds.'
    }
    $header = [EveryTwinsGuiNative]::FindWindowEx(
        $List,
        [IntPtr]::Zero,
        'SysHeader32',
        $null)
    if ($header -eq [IntPtr]::Zero) {
        return 30
    }
    $headerRect = New-Object EveryTwinsGuiNative+RECT
    if (-not [EveryTwinsGuiNative]::GetWindowRect($header, [ref]$headerRect)) {
        return 30
    }
    return [Math]::Max(20, ($headerRect.Bottom - $listRect.Top) + 10)
}

function Wait-ScanIdle([IntPtr]$Window, [datetime]$Deadline) {
    while ((Get-Date) -lt $Deadline) {
        $menu = [EveryTwinsGuiNative]::GetMenu($Window)
        if ($menu -ne [IntPtr]::Zero) {
            $state = [EveryTwinsGuiNative]::GetMenuState($menu, 1001, $MF_BYCOMMAND)
            if (($state -band ($MF_DISABLED -bor $MF_GRAYED)) -eq 0) {
                return
            }
        }
        Start-Sleep -Milliseconds 250
    }
    throw 'EveryTwins scan did not return to the idle state.'
}

function Wait-CleanupCommandEnabled([IntPtr]$Window, [datetime]$Deadline) {
    while ((Get-Date) -lt $Deadline) {
        $menu = [EveryTwinsGuiNative]::GetMenu($Window)
        if ($menu -ne [IntPtr]::Zero) {
            $state = [EveryTwinsGuiNative]::GetMenuState($menu, 1006, $MF_BYCOMMAND)
            if (($state -band ($MF_DISABLED -bor $MF_GRAYED)) -eq 0) {
                return
            }
        }
        Start-Sleep -Milliseconds 100
    }
    throw 'Cleanup command did not become enabled after selecting the first group.'
}

function Find-CleanupConfirmationDialog() {
    $dialog = [EveryTwinsGuiNative]::FindWindowEx(
        [IntPtr]::Zero,
        [IntPtr]::Zero,
        '#32770',
        $cleanupDialogTitle)
    if ($dialog -eq [IntPtr]::Zero) {
        $dialog = [EveryTwinsGuiNative]::FindWindow($null, $cleanupDialogTitle)
    }
    return $dialog
}

function Invoke-ListMouseClick([IntPtr]$Window, [IntPtr]$List, [int]$X, [int]$Y) {
    $listRect = New-Object EveryTwinsGuiNative+RECT
    if (-not [EveryTwinsGuiNative]::GetWindowRect($List, [ref]$listRect)) {
        throw 'Unable to query result list bounds.'
    }
    [void][EveryTwinsGuiNative]::SetForegroundWindow($Window)
    [void][EveryTwinsGuiNative]::SetCursorPos($listRect.Left + $X, $listRect.Top + $Y)
    [EveryTwinsGuiNative]::mouse_event(
        $MOUSEEVENTF_LEFTDOWN,
        0,
        0,
        0,
        [UIntPtr]::Zero)
    [EveryTwinsGuiNative]::mouse_event(
        $MOUSEEVENTF_LEFTUP,
        0,
        0,
        0,
        [UIntPtr]::Zero)
}

function Invoke-ListMouseDoubleClick([IntPtr]$Window, [IntPtr]$List, [int]$X, [int]$Y) {
    Invoke-ListMouseClick $Window $List $X $Y
    Start-Sleep -Milliseconds 80
    Invoke-ListMouseClick $Window $List $X $Y
}

$process = Start-Process -FilePath $GuiPath -PassThru
$window = [IntPtr]::Zero
$cleanupDialog = [IntPtr]::Zero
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
    # Keep a disposable fixture group ahead of the large user-provided files
    # when the test root contains both. This is still sample-hash validation.
    Set-ComboIndex $window 2005 1 | Out-Null
    Set-ComboIndex $window 2007 1 | Out-Null
    if ((Get-ComboIndex $window 2007) -ne 1) {
        throw 'Unable to select sample-hash verification for the GUI smoke test.'
    }

    Send-Command $window 1001
    $rows = 0
    while ((Get-Date) -lt $deadline) {
        if (-not [EveryTwinsGuiNative]::IsWindow($window)) { throw 'EveryTwins window closed during scan.' }
        $rows = [EveryTwinsGuiNative]::SendMessage($([EveryTwinsGuiNative]::GetDlgItem($window, 2006)), $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
        if ($rows -gt 0) { break }
        Start-Sleep -Milliseconds 250
    }

    $results = [EveryTwinsGuiNative]::GetDlgItem($window, 2006)
    if ($ExerciseCleanup) {
        # Do not select the first row from a partial result list. The first
        # group can change while scan events are still being appended.
        Wait-ScanIdle $window (Get-Date).AddSeconds($TimeoutSeconds)
        $rows = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
    }
    if ($SelectFirstGroup -and $rows -gt 0 -and -not $ExerciseCleanup) {
        $rowX = 10
        $rowY = Get-FirstResultRowY $results
        Invoke-ListMouseClick $window $results $rowX $rowY
        Start-Sleep -Milliseconds 250
    }
    if ($ExpandFirstGroup -and $rows -gt 0) {
        $rowX = 100
        $rowY = Get-FirstResultRowY $results
        $rowsBeforeExpand = $rows
        Invoke-ListMouseDoubleClick $window $results $rowX $rowY
        $expandDeadline = (Get-Date).AddSeconds([Math]::Min(10, $TimeoutSeconds))
        do {
            Start-Sleep -Milliseconds 100
            $rows = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
        } while ($rows -le $rowsBeforeExpand -and (Get-Date) -lt $expandDeadline)
        if ($rows -le $rowsBeforeExpand) {
            throw 'The first duplicate group did not expand.'
        }
    }

    if ($ExerciseCleanup) {
        if ($rows -le 0) {
            throw 'Cleanup test has no visible duplicate group after the scan completed.'
        }
        $rowX = 10
        $rowY = Get-FirstResultRowY $results
        Invoke-ListMouseClick $window $results $rowX $rowY
        Wait-CleanupCommandEnabled $window (Get-Date).AddSeconds(5)
        $rowsBeforeCleanup = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
        if ($rowsBeforeCleanup -le 0) {
            throw 'Cleanup test has no visible result row.'
        }
        [void][EveryTwinsGuiNative]::PostMessage($window, $WM_COMMAND, [IntPtr]1006, [IntPtr]::Zero)
        $dialogDeadline = (Get-Date).AddSeconds(10)
        while ((Get-Date) -lt $dialogDeadline) {
            $process.Refresh()
            if ($process.HasExited) {
                throw "EveryTwins exited before the cleanup confirmation (exit code $($process.ExitCode))."
            }
            $cleanupDialog = Find-CleanupConfirmationDialog
            if ($cleanupDialog -ne [IntPtr]::Zero) {
                break
            }
            Start-Sleep -Milliseconds 100
        }
        if ($cleanupDialog -eq [IntPtr]::Zero) {
            throw 'Cleanup confirmation dialog did not appear.'
        }
        [void][EveryTwinsGuiNative]::SendMessage(
            [EveryTwinsGuiNative]::GetDlgItem($cleanupDialog, $IDOK),
            $BM_CLICK,
            [IntPtr]::Zero,
            [IntPtr]::Zero)
        $cleanupDeadline = (Get-Date).AddSeconds($TimeoutSeconds)
        while ((Get-Date) -lt $cleanupDeadline) {
            $process.Refresh()
            if ($process.HasExited) {
                throw "EveryTwins exited during GUI cleanup (exit code $($process.ExitCode))."
            }
            $rowsAfterCleanup = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETITEMCOUNT, [IntPtr]::Zero, [IntPtr]::Zero).ToInt32()
            if ($rowsAfterCleanup -lt $rowsBeforeCleanup) {
                Write-Host "GUI cleanup smoke test passed: rows $rowsBeforeCleanup -> $rowsAfterCleanup; confirmation handled explicitly."
                break
            }
            Start-Sleep -Milliseconds 250
        }
        if ($rowsAfterCleanup -ge $rowsBeforeCleanup) {
            throw 'GUI cleanup did not remove a result row before the timeout.'
        }
    }

    $rect = New-Object EveryTwinsGuiNative+RECT
    if (-not [EveryTwinsGuiNative]::GetWindowRect($window, [ref]$rect)) { throw 'Unable to query GUI window bounds.' }
    if ($rect.Right -le $rect.Left -or $rect.Bottom -le $rect.Top) { throw 'GUI window bounds are invalid.' }
    if ($rows -le 0) {
        Write-Warning 'The scan completed without a visible duplicate row; verify that Everything has indexed the test root.'
    } else {
        $selected = [EveryTwinsGuiNative]::SendMessage($results, $LVM_GETNEXTITEM, [IntPtr](-1), [IntPtr]$LVNI_SELECTED).ToInt32()
        if (-not $ExerciseCleanup) {
            Write-Host "GUI smoke test passed: window responsive, rows=$rows, selected=$selected"
        }
    }
} finally {
    if ($cleanupDialog -ne [IntPtr]::Zero -and [EveryTwinsGuiNative]::IsWindow($cleanupDialog)) {
        [void][EveryTwinsGuiNative]::SendMessage(
            [EveryTwinsGuiNative]::GetDlgItem($cleanupDialog, $IDCANCEL),
            $BM_CLICK,
            [IntPtr]::Zero,
            [IntPtr]::Zero)
    }
    if (-not $KeepOpen -and $window -ne [IntPtr]::Zero -and [EveryTwinsGuiNative]::IsWindow($window)) {
        [void][EveryTwinsGuiNative]::PostMessage($window, $WM_CLOSE, [IntPtr]::Zero, [IntPtr]::Zero)
    }
    if (-not $KeepOpen -and $process -and -not $process.HasExited) {
        [void]$process.WaitForExit(5000)
    }
}
