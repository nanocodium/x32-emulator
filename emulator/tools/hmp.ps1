# Minimal QEMU HMP client over TCP for interactive debugging.
param(
  [string]$Qemu = "C:\Program Files\qemu\qemu-system-arm.exe",
  [string]$Elf = "D:\x32\emulator\run\dcpapp.elf",
  [string]$Log = "D:\x32\emulator\run\hmp.log",
  [int]$Port = 4444,
  [int]$BootMs = 2500,
  [string[]]$Commands = @("info registers")
)

$qargs = @(
  '-M','imx25-pdk',
  '-kernel',$Elf,
  '-display','none',
  '-serial','file:D:\x32\emulator\run\serial3.log',
  '-monitor',("tcp:127.0.0.1:{0},server,nowait" -f $Port),
  '-d','guest_errors,unimp',
  '-D',$Log,
  '-no-reboot'
)
$proc = Start-Process -FilePath $Qemu -ArgumentList $qargs -PassThru
Start-Sleep -Milliseconds 600

$client = New-Object System.Net.Sockets.TcpClient -ArgumentList '127.0.0.1',$Port
$stream = $client.GetStream()

function Send-Cmd([string]$c) {
  $bytes = [Text.Encoding]::ASCII.GetBytes($c + "`r`n")
  $stream.Write($bytes, 0, $bytes.Length)
  Start-Sleep -Milliseconds 300
  $out = ""
  while ($stream.DataAvailable) {
    $buf = New-Object byte[] 8192
    $n = $stream.Read($buf, 0, $buf.Length)
    if ($n -le 0) { break }
    $out += [Text.Encoding]::ASCII.GetString($buf, 0, $n)
    Start-Sleep -Milliseconds 80
  }
  return $out
}

Send-Cmd "" | Out-Null
Start-Sleep -Milliseconds $BootMs
Send-Cmd "stop" | Out-Null

foreach ($c in $Commands) {
  Write-Output "=== $c ==="
  Write-Output (Send-Cmd $c)
}
Send-Cmd "quit" | Out-Null
$client.Close()
if (-not $proc.HasExited) { $proc | Stop-Process -Force }
