# Disable Windows Defender SmartScreen and the legacy "Open File - Security Warning"
# for the current machine/user. Requires an elevated PowerShell window.
$ErrorActionPreference = 'Stop'

$paths = @(
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer',
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppHost',
    'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System',
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Attachments',
    'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Associations',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\AppHost',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\Policies\Attachments',
    'HKCU:\Software\Microsoft\Windows\CurrentVersion\Policies\Associations'
)
foreach ($path in $paths) {
    if (-not (Test-Path $path)) { New-Item -Path $path -Force | Out-Null }
}

# SmartScreen
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Explorer' -Name SmartScreenEnabled -Value 'Off' -Type String
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\AppHost' -Name EnableWebContentEvaluation -Value 0 -Type DWord
Set-ItemProperty 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System' -Name EnableSmartScreen -Value 0 -Type DWord
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer' -Name SmartScreenEnabled -Value 'Off' -Type String
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\AppHost' -Name EnableWebContentEvaluation -Value 0 -Type DWord

# Legacy Attachment Manager "Open File - Security Warning"
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Attachments' -Name SaveZoneInformation -Value 2 -Type DWord
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Attachments' -Name HideZoneInfoOnProperties -Value 1 -Type DWord
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Policies\Attachments' -Name SaveZoneInformation -Value 2 -Type DWord
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Policies\Attachments' -Name HideZoneInfoOnProperties -Value 1 -Type DWord
Set-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Associations' -Name LowRiskFileTypes -Value '.exe;.com;.bat;.cmd;.ps1;.msi;.vbs;.js' -Type String
Set-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Policies\Associations' -Name LowRiskFileTypes -Value '.exe;.com;.bat;.cmd;.ps1;.msi;.vbs;.js' -Type String

Get-Process -Name smartscreen -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue

Write-Host 'SmartScreen and legacy Open File warning disabled.'
Get-ItemProperty 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\System' -Name EnableSmartScreen
Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\Attachments' -Name SaveZoneInformation
