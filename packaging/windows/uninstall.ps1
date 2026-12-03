param(
    [string]$InstallDir = (Join-Path $env:ProgramFiles "Mokz"),
    [switch]$PauseOnExit
)

$ErrorActionPreference = "Stop"

function Wait-ExitPause {
    if ($PauseOnExit) {
        Write-Host ""
        Read-Host "Enter キーを押すとウィンドウを閉じます" | Out-Null
    }
}

function Test-IsAdministrator {
    $identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Register-DeleteOnReboot {
    param([string]$Path)
    if (-not ("MokzNativeMoveFile" -as [type])) {
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class MokzNativeMoveFile {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool MoveFileEx(string lpExistingFileName, string lpNewFileName, int dwFlags);
}
"@
    }
    # MOVEFILE_DELAY_UNTIL_REBOOT = 0x4
    [void][MokzNativeMoveFile]::MoveFileEx($Path, $null, 0x4)
}

$exitCode = 0
try {
    if (-not (Test-IsAdministrator)) {
        throw "管理者権限が必要です。uninstall.bat を実行するか、管理者 PowerShell から実行してください。"
    }

    $srcBinDir = $PSScriptRoot
    Write-Host "=== Mokz Japanese IME for Windows アンインストール ===" -ForegroundColor Cyan

    Write-Host "[1/4] 稼働中の変換サーバーを停止しています..."
    foreach ($cli in @((Join-Path $InstallDir "mokz_ipc_cli.exe"), (Join-Path $srcBinDir "mokz_ipc_cli.exe"))) {
        if (Test-Path -LiteralPath $cli) {
            try {
                & $cli --shutdown --no-autostart 2>$null | Out-Null
            } catch {
            }
            break
        }
    }
    $deadline = (Get-Date).AddSeconds(5)
    while ((Get-Date) -lt $deadline) {
        $procs = Get-Process -Name "mokz_server" -ErrorAction SilentlyContinue
        if (-not $procs) { break }
        Start-Sleep -Milliseconds 250
    }
    Get-Process -Name "mokz_server" -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 400

    Write-Host "[2/4] TSF TIP DLL (x64 / x86) の登録を解除しています..."
    $regsvr64 = Join-Path $env:SystemRoot "System32\regsvr32.exe"
    $dll64 = Join-Path $InstallDir "mokz_tsf_x64.dll"
    if (-not (Test-Path -LiteralPath $dll64)) {
        $dll64 = Join-Path $srcBinDir "mokz_tsf_x64.dll"
    }
    if (Test-Path -LiteralPath $dll64) {
        Start-Process -FilePath $regsvr64 -ArgumentList @("/u", "/s", "`"$dll64`"") -Wait | Out-Null
    }

    $regsvr32 = Join-Path $env:SystemRoot "SysWOW64\regsvr32.exe"
    $dll32 = Join-Path $InstallDir "mokz_tsf_x86.dll"
    if (-not (Test-Path -LiteralPath $dll32)) {
        $dll32 = Join-Path $srcBinDir "mokz_tsf_x86.dll"
    }
    if ((Test-Path -LiteralPath $regsvr32) -and (Test-Path -LiteralPath $dll32)) {
        Start-Process -FilePath $regsvr32 -ArgumentList @("/u", "/s", "`"$dll32`"") -Wait | Out-Null
    }

    Write-Host "[3/4] レジストリ設定および自動起動を削除しています..."
    $runKey = "HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Run"
    if (Test-Path $runKey) {
        Remove-ItemProperty -Path $runKey -Name "MokzServer" -ErrorAction SilentlyContinue
    }
    if (Test-Path "HKLM:\SOFTWARE\Mokz") {
        Remove-Item -Path "HKLM:\SOFTWARE\Mokz" -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Host "[4/4] インストール済みファイルを削除しています..."
    $needsReboot = $false
    if (Test-Path -LiteralPath $InstallDir) {
        try {
            Remove-Item -LiteralPath $InstallDir -Recurse -Force -ErrorAction Stop
        } catch {
            # 一部の DLL が起動中アプリにロックされている場合は再起動後削除を予約
            Get-ChildItem -LiteralPath $InstallDir -Recurse -Force -ErrorAction SilentlyContinue |
                Sort-Object { $_.FullName.Length } -Descending |
                ForEach-Object {
                    try {
                        Remove-Item -LiteralPath $_.FullName -Force -ErrorAction Stop
                    } catch {
                        Register-DeleteOnReboot -Path $_.FullName
                        $needsReboot = $true
                    }
                }
            if (Test-Path -LiteralPath $InstallDir) {
                try {
                    Remove-Item -LiteralPath $InstallDir -Force -ErrorAction Stop
                } catch {
                    Register-DeleteOnReboot -Path $InstallDir
                    $needsReboot = $true
                }
            }
        }
    }

    Write-Host ""
    Write-Host "アンインストールが完了しました。" -ForegroundColor Green
    if ($needsReboot) {
        Write-Host "  ※ 使用中だった一部の DLL は次回 Windows 再起動時に自動削除されます。" -ForegroundColor Yellow
    }
    Write-Host "  ※ ユーザー学習履歴 (%LOCALAPPDATA%\Mokz) は保持されています。不要な場合は手動で削除してください。"
} catch {
    $exitCode = 1
    Write-Host ""
    Write-Host "[エラー] アンインストールに失敗しました: $($_.Exception.Message)" -ForegroundColor Red
}

Wait-ExitPause
exit $exitCode
