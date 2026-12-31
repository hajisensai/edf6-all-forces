# 笔记本端的常驻隧道（计划任务以 SYSTEM 身份开机运行；remote_live_setup.ps1 安装）。
# 主动连到测试方的公网入口，把那边 127.0.0.1:<Port> 接到本机的 SSH；断了 15 秒后重连。
param([Parameter(Mandatory)][int]$Port, [string]$Log)
$here = $PSScriptRoot
$to = [IO.File]::ReadAllText((Join-Path $here 'tunnel.json')) | ConvertFrom-Json
$exe = @("$env:SystemRoot\System32\OpenSSH\ssh.exe", "$env:ProgramFiles\OpenSSH\ssh.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
$options = @('-N', '-T', '-F', 'none', '-i', "`"$here\tunnel.key`"", '-p', $to.port, '-R', "127.0.0.1:${Port}:127.0.0.1:22")
foreach ($o in 'BatchMode=yes', 'IdentitiesOnly=yes', 'ExitOnForwardFailure=yes', 'ConnectTimeout=20', 'ServerAliveInterval=30',
    'ServerAliveCountMax=3', 'StrictHostKeyChecking=yes', "UserKnownHostsFile=\`"$here\known_hosts\`"") { $options += @('-o', "`"$o`"") }
$options += "$($to.user)@$($to.host)"
if ($Log) {    # 安装时试连一次：交回进程，由安装脚本看日志
    return Start-Process $exe -ArgumentList (@('-v') + $options) -WindowStyle Hidden -PassThru -RedirectStandardError $Log
}
while ($true) {
    Start-Process $exe -ArgumentList $options -WindowStyle Hidden -Wait
    Start-Sleep -Seconds 15
}
