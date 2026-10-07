# Run the guest under QEMU with arbitrary extra args, capture serial + traces, bounded run.
param(
  [string]$Qemu = "C:\Program Files\qemu\qemu-system-arm.exe",
  [string]$Elf = "D:\x32\emulator\run\dcpapp.elf",
  [string]$OutDir = "D:\x32\emulator\run",
  [int]$Seconds = 8,
  [string[]]$Extra = @()
)
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$serial = Join-Path $OutDir "serial_exp.log"
$stdout = Join-Path $OutDir "stdout_exp.log"
$stderr = Join-Path $OutDir "stderr_exp.log"
$qlog   = Join-Path $OutDir "qemu_exp.log"

$base = @(
  '-M','imx25-pdk',
  '-kernel',$Elf,
  '-display','none',
  '-serial',("file:{0}" -f $serial),
  '-monitor','none',
  '-d','guest_errors,unimp',
  '-D',$qlog,
  '-no-reboot'
) + $Extra

$p = Start-Process -FilePath $Qemu -ArgumentList $base -PassThru -RedirectStandardOutput $stdout -RedirectStandardError $stderr
Start-Sleep -Seconds $Seconds
if (-not $p.HasExited) { $p | Stop-Process -Force }
Start-Sleep -Milliseconds 300
Write-Output "=== serial ==="
if (Test-Path $serial) { Get-Content $serial -TotalCount 60 }
Write-Output "=== stderr (first 40 lines) ==="
if (Test-Path $stderr) { Get-Content $stderr -TotalCount 40 }
Write-Output "=== qemu.log size ==="
if (Test-Path $qlog) { (Get-Item $qlog).Length }
