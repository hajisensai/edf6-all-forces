# 撤销 remote_live_setup.ps1 的改动（kit 打进压缩包，由「撤销.cmd」提权后运行）：断开隧道、拿掉测试用公钥、
# 还原 SSH 服务和自动睡眠。游戏、插件和 %USERPROFILE%\EDF6RemoteTest 里的测试文件不动。
param([Parameter(Mandatory)][string]$User, [Parameter(Mandatory)][string]$Sid, [switch]$Admin)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$own = Join-Path $env:ProgramData 'EDF6RemoteTunnel'
$ssh = Join-Path $env:ProgramData 'ssh'

try {
    $record = Join-Path $own 'before.json'
    $before = if (Test-Path $record) { Get-Content -Raw -Encoding UTF8 $record | ConvertFrom-Json }

    Stop-ScheduledTask -TaskName EDF6RemoteTunnel -ErrorAction SilentlyContinue
    Unregister-ScheduledTask -TaskName EDF6RemoteTunnel -Confirm:$false -ErrorAction SilentlyContinue
    Get-CimInstance Win32_Process -Filter "Name='ssh.exe'" | Where-Object { $_.CommandLine -like '*EDF6RemoteTunnel*' } |
        ForEach-Object { Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue }

    $key = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'key.pub')).Trim()
    $home2 = (Get-ItemProperty "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\ProfileList\$Sid").ProfileImagePath
    foreach ($file in (Join-Path $ssh 'administrators_authorized_keys'), (Join-Path $home2 '.ssh\authorized_keys')) {
        if (-not (Test-Path -LiteralPath $file)) { continue }
        $lines = @([IO.File]::ReadAllLines($file))
        if ($lines -contains $key) { [IO.File]::WriteAllLines($file, [string[]]@($lines | Where-Object { $_ -ne $key })) }
    }

    if ($before) {
        if ($before.sshd -eq 'none') {
            $product = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\*' |
                Where-Object { $_.PSObject.Properties['DisplayName'] -and $_.DisplayName -eq 'OpenSSH' } | Select-Object -First 1
            if ($product) {
                $p = Start-Process msiexec.exe -Wait -PassThru -ArgumentList '/x', $product.PSChildName, '/qn', '/norestart'
                if ($p.ExitCode -notin 0, 3010) { throw "卸载 OpenSSH 失败，代码 $($p.ExitCode)" }
            }
            if (Get-Service sshd -ErrorAction SilentlyContinue) { throw 'SSH 服务没有卸载掉' }    # 记录留着，可以再撤销一次
        } elseif ($before.sshd -eq 'stopped') {
            Stop-Service sshd -Force
            $saved = Join-Path $own 'sshd_config.before'
            if (Test-Path $saved) { [IO.File]::WriteAllBytes((Join-Path $ssh 'sshd_config'), [IO.File]::ReadAllBytes($saved)) }
            Set-Service sshd -StartupType $before.start
        } else {
            Set-Service sshd -StartupType $before.start
            Restart-Service sshd
        }
        foreach ($pair in @('STANDBYIDLE', $before.standby), @('HIBERNATEIDLE', $before.hibernate)) {
            if ($null -ne $pair[1]) { & powercfg.exe /setacvalueindex SCHEME_CURRENT SUB_SLEEP $pair[0] $pair[1] }
        }
        & powercfg.exe /setactive SCHEME_CURRENT
    }
    if (Test-Path $own) { Remove-Item -Recurse -Force $own }
    Write-Host "`n已撤销：远程连接断开，睡眠设置还原。" -ForegroundColor Green
    if (-not $before) { Write-Host '没有改动前的记录：SSH 服务和睡眠设置保持现状，要还原请找朋友。' -ForegroundColor Yellow }
} catch {
    Write-Host "`n没弄成，把这个窗口截图发给朋友：" -ForegroundColor Red
    Write-Host $_.Exception.Message -ForegroundColor Red
    Write-Host $_.InvocationInfo.PositionMessage
}
Read-Host "`n按回车关闭"
