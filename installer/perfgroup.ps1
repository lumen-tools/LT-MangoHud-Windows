# Adds or removes the signed-in user to/from "Performance Log Users"
# (needed to read Windows present events without admin rights).
# Usage: perfgroup.ps1 add|remove [DOMAIN\user]
# Exit codes: 0 = changed, 10 = nothing to do, 1 = failed. Prints the user name.
param([string]$Action, [string]$User)
try {
    if (-not $User) {
        $User = (Get-CimInstance Win32_ComputerSystem).UserName
        if (-not $User) { $User = "$env:USERDOMAIN\$env:USERNAME" }
    }
    $sid = New-Object Security.Principal.SecurityIdentifier 'S-1-5-32-559'
    $group = $sid.Translate([Security.Principal.NTAccount]).Value.Split('\')[-1]
    [Console]::Out.Write($User)
    $verb = if ($Action -eq 'remove') { '/delete' } else { '/add' }
    $out = & net.exe localgroup "$group" "$User" $verb 2>&1
    if ($LASTEXITCODE -eq 0) { exit 0 }
    if ("$out" -match '1378|1377') { exit 10 }   # already a member / not a member
    exit 1
} catch {
    exit 1
}
