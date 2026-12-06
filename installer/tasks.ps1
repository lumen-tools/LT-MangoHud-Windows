# Creates/removes the scheduled tasks that start LT MangoHud Windows elevated
# without a UAC prompt.
#   "LT MangoHud Windows"        - at logon of the signed-in user (autostart)
#   "LT MangoHud Windows (Open)" - no trigger, used by the Start menu shortcut
# Usage: tasks.ps1 create <exe path> | tasks.ps1 remove
param([string]$Action, [string]$Exe)
$ErrorActionPreference = 'Stop'
$names = 'LT MangoHud Windows', 'LT MangoHud Windows (Open)'
try {
    if ($Action -eq 'remove') {
        foreach ($n in $names) { Unregister-ScheduledTask -TaskName $n -Confirm:$false -ErrorAction SilentlyContinue }
        exit 0
    }
    $user = (Get-CimInstance Win32_ComputerSystem).UserName
    if (-not $user) { $user = "$env:USERDOMAIN\$env:USERNAME" }
    $principal = New-ScheduledTaskPrincipal -UserId $user -LogonType Interactive -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew -Priority 4 -StartWhenAvailable
    $auto = New-ScheduledTaskAction -Execute $Exe -Argument '--autostart'
    $open = New-ScheduledTaskAction -Execute $Exe
    $trigger = New-ScheduledTaskTrigger -AtLogOn -User $user
    Register-ScheduledTask -TaskName $names[0] -Action $auto -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
    Register-ScheduledTask -TaskName $names[1] -Action $open -Principal $principal -Settings $settings -Force | Out-Null
    exit 0
} catch {
    Write-Output $_.Exception.Message
    exit 1
}
