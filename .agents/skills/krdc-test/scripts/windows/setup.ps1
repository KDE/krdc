# First logon: SSH for the test harness, then shut down to signal that setup finished.
Start-Transcript C:\krdc-setup.log
if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) { Add-WindowsCapability -Online -Name OpenSSH.Server~~~~0.0.1.0 }
Set-Service sshd -StartupType Automatic
Start-Service sshd
New-NetFirewallRule -Name krdc-sshd -DisplayName 'OpenSSH (krdc-test)' -Protocol TCP -LocalPort 22 -Action Allow -Direction Inbound -Profile Any
Copy-Item "$PSScriptRoot\id_ed25519.pub" C:\ProgramData\ssh\administrators_authorized_keys
icacls C:\ProgramData\ssh\administrators_authorized_keys /inheritance:r /grant 'Administrators:F' /grant 'SYSTEM:F'
New-ItemProperty HKLM:\SOFTWARE\OpenSSH -Name DefaultShell -Value 'C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe' -PropertyType String -Force
net accounts /maxpwage:unlimited
powercfg /change monitor-timeout-ac 0
powercfg /change standby-timeout-ac 0
'krdc-setup done'
Stop-Transcript
Copy-Item C:\krdc-setup.log $PSScriptRoot -ErrorAction SilentlyContinue
shutdown /s /t 5
