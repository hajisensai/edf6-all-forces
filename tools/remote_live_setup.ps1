# 笔记本端的一次性准备（tools/remote_live.py kit 打进压缩包，由「双击我.cmd」提权后运行）。
# 做四件事：装 / 启动 OpenSSH 服务（只听本机 127.0.0.1、只认密钥，不对外开端口；机主自己正在用的 SSH 服务不动）、
# 放测试用公钥、装一个开机自动连回测试方公网入口的隧道（remote_live_tunnel.ps1）、关掉插电时的自动睡眠。
# 改之前的状态记在 before.json，「撤销.cmd」（remote_live_undo.ps1）照着还原。
param([Parameter(Mandatory)][string]$User, [Parameter(Mandatory)][string]$Sid, [switch]$Admin)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$here = $PSScriptRoot
$ssh = Join-Path $env:ProgramData 'ssh'

function Install-Msi([string]$File, [string[]]$Options) {
    $sig = Get-AuthenticodeSignature $File
    if ($sig.Status -ne 'Valid') { throw "$File 的签名无效：$($sig.Status)" }
    $p = Start-Process msiexec.exe -Wait -PassThru -ArgumentList (@('/i', "`"$File`"", '/qn', '/norestart') + $Options)
    if ($p.ExitCode -notin 0, 3010) { throw "安装 $File 失败，代码 $($p.ExitCode)" }
}

function Set-KeyFile([string]$File, [string]$Key, [string[]]$Sids) {
    $lines = @()
    if (Test-Path -LiteralPath $File) { $lines = @([IO.File]::ReadAllLines($File)) }
    if ($lines -notcontains $Key) { [IO.File]::WriteAllLines($File, [string[]]($lines + $Key)) }   # 无 BOM，sshd 才认
    $grants = $Sids | ForEach-Object { "*${_}:F" }
    & icacls.exe $File /inheritance:r /grant:r $grants | Out-Null
    if ($LASTEXITCODE) { throw "设置 $File 的权限失败" }
}

# 只听本机、只认密钥。ListenAddress 是累加的，原有的要先注释掉。
function Set-LoopbackOnly([string]$Conf) {
    $head = @('ListenAddress 127.0.0.1', 'Port 22', 'PasswordAuthentication no')
    $rest = @([IO.File]::ReadAllLines($Conf) | Where-Object { $_ -notin $head } |
        ForEach-Object { if ($_ -match '^\s*(ListenAddress|Port|PasswordAuthentication)\s') { "#$_" } else { $_ } })
    [IO.File]::WriteAllLines($Conf, [string[]]($head + $rest))
}

# 插电时的秒数（powercfg 的输出随系统语言变，十六进制的当前值总在最后两行：插电、电池）。
function Get-AcSeconds([string]$Setting) {
    $hex = @(& powercfg.exe /q SCHEME_CURRENT SUB_SLEEP $Setting | Select-String '0x([0-9a-f]{8})\s*$' | ForEach-Object { $_.Matches[0].Groups[1].Value })
    if ($hex.Count -lt 2) { return $null }
    [Convert]::ToInt64($hex[-2], 16)
}

try {
    Write-Host '正在设置远程连接，请不要关闭这个窗口……'
    $key = [IO.File]::ReadAllText((Join-Path $here 'key.pub')).Trim()

    # 隧道的文件只有 SYSTEM 和管理员能碰：任务以 SYSTEM 运行，别人能改脚本就等于能提权。
    $own = Join-Path $env:ProgramData 'EDF6RemoteTunnel'
    New-Item -ItemType Directory -Force $own | Out-Null
    & icacls.exe $own /setowner '*S-1-5-32-544' | Out-Null
    & icacls.exe $own /inheritance:r /grant:r '*S-1-5-18:(OI)(CI)F' '*S-1-5-32-544:(OI)(CI)F' | Out-Null
    if ($LASTEXITCODE) { throw "设置 $own 的权限失败" }

    # 改动前的状态只记一次，先记再改：中途失败后重跑也知道哪些是我们弄的。
    # sshd：none 原来没有，stopped 有但没在用，running 机主自己在用。
    $conf = Join-Path $ssh 'sshd_config'
    $record = Join-Path $own 'before.json'
    if (-not (Test-Path $record)) {
        $service = Get-Service sshd -ErrorAction SilentlyContinue
        $state = if (-not $service) { 'none' } elseif ($service.Status -eq 'Running') { 'running' } else { 'stopped' }
        if ($state -eq 'stopped' -and (Test-Path $conf)) { Copy-Item $conf (Join-Path $own 'sshd_config.before') }
        @{ sshd = $state; start = $(if ($service) { "$($service.StartType)" }); standby = (Get-AcSeconds STANDBYIDLE)
           hibernate = (Get-AcSeconds HIBERNATEIDLE) } | ConvertTo-Json | Set-Content -Encoding UTF8 $record
    }
    $before = Get-Content -Raw -Encoding UTF8 $record | ConvertFrom-Json

    if ($before.sshd -ne 'running') {
        if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) {
            Install-Msi (Join-Path $here 'openssh.msi') @('ADDLOCAL=Server,Client')
        }
        Set-Service sshd -StartupType Manual    # 原来禁用的启动不了
        if (-not (Test-Path $conf)) { Start-Service sshd }    # 首次启动会生成 sshd_config 和主机密钥
        Stop-Service sshd -Force
        Set-LoopbackOnly $conf
    }
    Set-Service sshd -StartupType Automatic
    Start-Service sshd
    if ($before.sshd -ne 'running') {
        $id = (Get-CimInstance Win32_Service -Filter "Name='sshd'").ProcessId
        $open = @()
        for ($i = 0; $i -lt 20 -and -not $open; $i++) {
            Start-Sleep -Milliseconds 500
            $open = @(Get-NetTCPConnection -State Listen -OwningProcess $id -ErrorAction SilentlyContinue)
        }
        if (-not $open -or @($open | Where-Object LocalAddress -ne '127.0.0.1')) {
            Stop-Service sshd -Force
            Set-Service sshd -StartupType Disabled
            throw "SSH 服务没有只听本机（$($open.LocalAddress -join '、')），已停掉"
        }
    }

    # 管理员账户的公钥只认 ProgramData 那份，普通账户只认自己目录那份。
    if ($Admin) {
        Set-KeyFile (Join-Path $ssh 'administrators_authorized_keys') $key @('S-1-5-18', 'S-1-5-32-544')
    } else {
        $home2 = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$Sid").ProfileImagePath
        $dir = Join-Path $home2 '.ssh'
        New-Item -ItemType Directory -Force $dir | Out-Null
        Set-KeyFile (Join-Path $dir 'authorized_keys') $key @('S-1-5-18', 'S-1-5-32-544', $Sid)
    }

    $task = 'EDF6RemoteTunnel'
    Stop-ScheduledTask -TaskName $task -ErrorAction SilentlyContinue
    # 停任务不一定带走它的 ssh.exe，留着会占住原来的编号。
    Get-CimInstance Win32_Process -Filter "Name='ssh.exe'" | Where-Object { $_.CommandLine -like '*EDF6RemoteTunnel*' } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }
    $dir = $own
    foreach ($f in 'tunnel.ps1', 'tunnel.json', 'tunnel.key', 'known_hosts') {
        $to = Join-Path $dir $f
        [IO.File]::WriteAllBytes($to, [IO.File]::ReadAllBytes((Join-Path $here $f)))
        & icacls.exe $to /setowner '*S-1-5-32-544' | Out-Null
        & icacls.exe $to /reset | Out-Null
        if ($LASTEXITCODE) { throw "设置 $to 的权限失败" }
    }

    # 编号就是对面的端口。先试上次的，再从本机固定的起点往后找没被占的。
    $ports = @(([IO.File]::ReadAllText((Join-Path $dir 'tunnel.json')) | ConvertFrom-Json).ports)
    $guid = [guid](Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Cryptography').MachineGuid
    $first = [int]($guid.ToByteArray()[0]) % $ports.Count
    $tries = @(0..($ports.Count - 1) | ForEach-Object { $ports[($first + $_) % $ports.Count] })
    $saved = Join-Path $dir 'port.txt'
    if (Test-Path $saved) { $tries = @([int][IO.File]::ReadAllText($saved)) + $tries; Start-Sleep -Seconds 5 }
    $port = 0
    foreach ($try in $tries) {
        $log = Join-Path $dir 'first-try.log'
        $p = & (Join-Path $dir 'tunnel.ps1') -Port $try -Log $log
        $text = ''
        for ($i = 0; $i -lt 60 -and -not $p.HasExited -and $text -notmatch 'remote forward success'; $i++) {
            Start-Sleep -Milliseconds 500
            $text = [string](Get-Content $log -Raw -ErrorAction SilentlyContinue)
        }
        if (-not $p.HasExited) { $p.Kill(); $p.WaitForExit() }
        $text = [string](Get-Content $log -Raw)
        if ($text -match 'remote forward success') { $port = $try; break }
        if ($text -notmatch 'remote port forwarding failed') { throw "连不上测试方的入口：`n$text" }
    }
    if (-not $port) { throw '测试方入口的编号都被占用了' }
    [IO.File]::WriteAllText($saved, "$port")
    Start-Sleep -Seconds 3    # 等对面放开刚才试连占的端口

    $action = New-ScheduledTaskAction -Execute 'powershell.exe' `
        -Argument "-NoProfile -NonInteractive -ExecutionPolicy Bypass -File `"$dir\tunnel.ps1`" -Port $port"
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable `
        -ExecutionTimeLimit ([TimeSpan]::Zero) -RestartCount 999 -RestartInterval (New-TimeSpan -Minutes 1)
    Register-ScheduledTask -TaskName $task -Action $action -Trigger (New-ScheduledTaskTrigger -AtStartup) -Settings $settings `
        -User 'S-1-5-18' -RunLevel Highest -Force | Out-Null
    Start-ScheduledTask -TaskName $task

    # 插着电时不自动睡眠（待机会断开隧道、暂停测试）；屏幕照常关，用电池时不变。
    & powercfg.exe /change standby-timeout-ac 0
    & powercfg.exe /change hibernate-timeout-ac 0

    $info = "用户名: $User`r`n编号: $port"
    try { Set-Clipboard $info } catch { }
    Write-Host "`n弄好了！把下面两行发给朋友（已经复制好，直接去微信里粘贴就行）：`n" -ForegroundColor Green
    Write-Host $info -ForegroundColor Yellow
    Write-Host "`n如果这台电脑还没玩过 EDF6：请先从 Steam 打开一次，看到主菜单后退出。"
    Write-Host "`n平时保持开机、插着电、开着盖、Steam 登录着就可以。插电时的自动睡眠已经关掉（屏幕照常会黑）。"
} catch {
    Write-Host "`n没弄成，把这个窗口截图发给朋友：" -ForegroundColor Red
    Write-Host $_.Exception.Message -ForegroundColor Red
    Write-Host $_.InvocationInfo.PositionMessage
}
Read-Host "`n按回车关闭"
