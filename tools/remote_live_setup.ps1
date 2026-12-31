# 笔记本端的一次性准备（tools/remote_live.py kit 打进压缩包，由「双击我.cmd」提权后运行）。
# 只做三件事：装 / 启动 OpenSSH 服务、放测试用公钥、放行防火墙（只限局域网和 Tailscale）；包里带 Tailscale 时顺便连上。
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

try {
    Write-Host '正在设置远程连接，请不要关闭这个窗口……'
    $key = [IO.File]::ReadAllText((Join-Path $here 'key.pub')).Trim()

    if (-not (Get-Service sshd -ErrorAction SilentlyContinue)) {
        Install-Msi (Join-Path $here 'openssh.msi') @('ADDLOCAL=Server')
        Start-Service sshd    # 首次启动会生成 sshd_config 和主机密钥
        $conf = Join-Path $ssh 'sshd_config'
        $text = [IO.File]::ReadAllText($conf)
        [IO.File]::WriteAllText($conf, "PasswordAuthentication no`r`n" + $text)   # 只许密钥登录；先出现的设置生效
        Restart-Service sshd
    }
    Set-Service sshd -StartupType Automatic
    Start-Service sshd

    # 管理员账户的公钥只认 ProgramData 那份，普通账户只认自己目录那份。
    if ($Admin) {
        Set-KeyFile (Join-Path $ssh 'administrators_authorized_keys') $key @('S-1-5-18', 'S-1-5-32-544')
    } else {
        $home2 = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$Sid").ProfileImagePath
        $dir = Join-Path $home2 '.ssh'
        New-Item -ItemType Directory -Force $dir | Out-Null
        Set-KeyFile (Join-Path $dir 'authorized_keys') $key @('S-1-5-18', 'S-1-5-32-544', $Sid)
    }

    $from = @('LocalSubnet', '100.64.0.0/10')
    Get-NetFirewallRule -DisplayName 'OpenSSH*' -ErrorAction SilentlyContinue |
        Where-Object { $_.Direction -eq 'Inbound' } | Set-NetFirewallRule -RemoteAddress $from
    if (-not (Get-NetFirewallRule -Name 'EDF6RemoteTest' -ErrorAction SilentlyContinue)) {
        New-NetFirewallRule -Name 'EDF6RemoteTest' -DisplayName 'EDF6 remote test (SSH)' -Direction Inbound `
            -Protocol TCP -LocalPort 22 -Action Allow -Profile Any -RemoteAddress $from | Out-Null
    }

    $ts = Join-Path $here 'tailscale.msi'
    if (Test-Path -LiteralPath $ts) {
        $exe = Join-Path $env:ProgramFiles 'Tailscale\tailscale.exe'
        if (-not (Test-Path $exe)) { Install-Msi $ts @('TS_NOLAUNCH=1') }
        $auth = [IO.File]::ReadAllText((Join-Path $here 'tailscale.key')).Trim()
        & $exe up --unattended=true "--auth-key=$auth"
        if ($LASTEXITCODE) { throw "Tailscale 没连上，代码 $LASTEXITCODE" }
    }

    $ips = Get-NetIPAddress -AddressFamily IPv4 | Where-Object {
        $_.AddressState -eq 'Preferred' -and $_.IPAddress -notmatch '^(127\.|169\.254\.)' } | ForEach-Object { $_.IPAddress }
    $info = "用户名: $User`r`n地址: $($ips -join ', ')"
    try { Set-Clipboard $info } catch { }
    Write-Host "`n弄好了！把下面两行发给朋友（已经复制好，直接去微信里粘贴就行）：`n" -ForegroundColor Green
    Write-Host $info -ForegroundColor Yellow
    Write-Host "`n平时保持开机、插着电、Steam 登录着就可以。"
} catch {
    Write-Host "`n没弄成，把这个窗口截图发给朋友：" -ForegroundColor Red
    Write-Host $_.Exception.Message -ForegroundColor Red
    Write-Host $_.InvocationInfo.PositionMessage
}
Read-Host "`n按回车关闭"
