<#
  Show how the servers on EC2 stand, without changing anything: each
  service and whether it starts on boot, which game server set is live,
  which one is still finishing matches after a deploy (and how many are
  left), the open ports, the matchmaker's latest summary line and whether
  maintenance is on.

    .\tools\ec2_status.ps1
#>
param(
    [string]$HostName = '35.75.139.198',
    [string]$User = 'ec2-user',
    [string]$Key = "$env:USERPROFILE\Desktop\HAL\us-shushoku-key.pem"
)
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Key)) { throw "SSH key not found: $Key" }

# The status lines are in Japanese (UTF-8)
$oldEncoding = [Console]::OutputEncoding
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8
try {
    # remote_status.sh arrives with the deploy. Strip CR in a copy so this stays read-only.
    & ssh -i $Key "$User@$HostName" 'tr -d ''\r'' < ~/deploy/remote_status.sh | bash -s'
    if ($LASTEXITCODE -ne 0) { throw "ssh failed (exit $LASTEXITCODE)" }
}
finally { [Console]::OutputEncoding = $oldEncoding }
