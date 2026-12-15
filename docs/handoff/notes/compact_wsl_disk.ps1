# Shrinks the WSL disk image file so C: gets back the space freed inside it.
# Run from an ELEVATED PowerShell (Run as administrator). It stops WSL first.
$vhd = 'C:\Users\mrobe\AppData\Local\wsl\{706eb6d9-6058-462d-bed7-54677ce8235a}\ext4.vhdx'
$before = [math]::Round((Get-Item $vhd).Length / 1GB, 1)
wsl.exe --shutdown
Start-Sleep -Seconds 8
$script = @"
select vdisk file="$vhd"
attach vdisk readonly
compact vdisk
detach vdisk
"@
$tmp = Join-Path $env:TEMP 'compact_wsl_disk.diskpart.txt'
Set-Content -Path $tmp -Value $script -Encoding ascii
diskpart /s $tmp
Remove-Item $tmp -ErrorAction SilentlyContinue
$after = [math]::Round((Get-Item $vhd).Length / 1GB, 1)
"WSL disk image: $before GB -> $after GB; C: free now $([math]::Round((Get-PSDrive C).Free/1GB,1)) GB"
