<#
.SYNOPSIS
Safe Windows <-> GitHub sync helper for NetAudioVS.
Examples:
  .\scripts\sync.ps1 -Action pull
  .\scripts\sync.ps1 -Action push -Message "feat(windows): update WDM"
  .\scripts\sync.ps1 -Action install-auto-pull -IntervalSeconds 60
  .\scripts\sync.ps1 -Action install-auto-sync -IntervalSeconds 120
  .\scripts\sync.ps1 -Action uninstall-auto-sync
#>
param(
    [ValidateSet("pull", "push", "auto", "install-auto-pull", "install-auto-sync", "uninstall-auto-sync", "status")]
    [string]$Action = "status",
    [string]$Message = "",
    [int]$IntervalSeconds = 60
)

$ErrorActionPreference = "Stop"
$Repo = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$TaskName = "NetAudioVS-GitAutoSync"

function Test-ConflictActive {
    $gitDir = (git -C $Repo rev-parse --git-dir).Trim()
    if (-not [System.IO.Path]::IsPathRooted($gitDir)) {
        $gitDir = Join-Path $Repo $gitDir
    }
    return (Test-Path (Join-Path $gitDir "rebase-merge")) -or
           (Test-Path (Join-Path $gitDir "rebase-apply")) -or
           (Test-Path (Join-Path $gitDir "MERGE_HEAD"))
}

function Ensure-GitConfig {
    # Prevent Windows from stripping executable bit on macOS .sh files
    git -C $Repo config core.fileMode false | Out-Null
    $name = (git -C $Repo config user.name 2>$null)
    if (-not $name) { git -C $Repo config user.name $env:USERNAME }
    $email = (git -C $Repo config user.email 2>$null)
    if (-not $email) { git -C $Repo config user.email "$($env:USERNAME)@$($env:COMPUTERNAME).local" }
}

function Invoke-Pull {
    if (Test-ConflictActive) {
        Write-Warning "Skipped pull: rebase or merge conflict is active."
        return $false
    }
    $branch = (git -C $Repo rev-parse --abbrev-ref HEAD).Trim()
    git -C $Repo pull --rebase --autostash origin $branch
    return $true
}

function Invoke-Push([string]$CommitMsg) {
    Ensure-GitConfig
    if (-not (Invoke-Pull)) { return }
    $dirty = git -C $Repo status --porcelain
    if ($dirty) {
        if (-not $CommitMsg) { $CommitMsg = "sync ($($env:COMPUTERNAME)): update" }
        git -C $Repo add -A
        git -C $Repo commit -m $CommitMsg
    }
    $branch = (git -C $Repo rev-parse --abbrev-ref HEAD).Trim()
    git -C $Repo push origin $branch
}

function Install-SyncTask([string]$Mode, [int]$Seconds) {
    Ensure-GitConfig
    $mins = [Math]::Max(1, [int][Math]::Ceiling($Seconds / 60.0))
    $scriptPath = Join-Path $Repo "scripts\sync.ps1"
    $arg = "-NoProfile -NonInteractive -WindowStyle Hidden -ExecutionPolicy Bypass -File `"$scriptPath`" -Action $Mode"
    $actionObj = New-ScheduledTaskAction -Execute "powershell.exe" -Argument $arg
    $triggerObj = New-ScheduledTaskTrigger -Once -At (Get-Date).AddSeconds(10) `
        -RepetitionInterval (New-TimeSpan -Minutes $mins) `
        -RepetitionDuration (New-TimeSpan -Days 3650)
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable
    Register-ScheduledTask -TaskName $TaskName -Action $actionObj -Trigger $triggerObj -Settings $settings -Force | Out-Null
    Write-Host "Installed Task Scheduler job '$TaskName' ($Mode every $mins min)."
}

switch ($Action) {
    "pull" {
        Ensure-GitConfig
        Invoke-Pull | Out-Null
    }
    "push" {
        Invoke-Push $Message
    }
    "auto" {
        Ensure-GitConfig
        if (-not (Invoke-Pull)) { exit 1 }
        $dirty = git -C $Repo status --porcelain
        if ($dirty) {
            $msg = if ($Message) { $Message } else { "auto-sync ($($env:COMPUTERNAME))" }
            git -C $Repo add -A
            git -C $Repo commit -m $msg
            $branch = (git -C $Repo rev-parse --abbrev-ref HEAD).Trim()
            git -C $Repo push origin $branch
        }
    }
    "install-auto-pull" {
        Install-SyncTask "pull" $IntervalSeconds
    }
    "install-auto-sync" {
        Install-SyncTask "auto" $IntervalSeconds
    }
    "uninstall-auto-sync" {
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false -ErrorAction SilentlyContinue
        Write-Host "Removed Task Scheduler job '$TaskName'."
    }
    "status" {
        git -C $Repo status -sb
        $task = Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
        if ($task) {
            Write-Host "ScheduledTask: installed ($($task.State))"
        } else {
            Write-Host "ScheduledTask: not installed"
        }
    }
}
