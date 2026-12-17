$ErrorActionPreference = 'Stop'
$root = 'C:\Users\ReaP\EqualizerAPO-Enhanced'
$src = Join-Path $root 'build\optimized'
$dst = 'C:\Program Files\EqualizerAPO'
$bak = Join-Path $dst 'backup-eapo-enhanced'
$log = Join-Path $root 'test\elevated-install-result.txt'
$files = @('EqualizerAPO.dll', 'fftw3f.dll', 'fftw3f_threads.dll', 'sndfile.dll')

function Write-Log([string]$message)
{
    Add-Content -LiteralPath $log -Value $message -Encoding UTF8
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
Set-Content -LiteralPath $log -Value ("START " + (Get-Date -Format o) + " user=" + $identity.Name + " elevated=" + $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) -Encoding UTF8

try
{
    if (-not (Test-Path -LiteralPath $bak))
    {
        New-Item -ItemType Directory -Path $bak -Force | Out-Null
    }

    foreach ($f in $files)
    {
        $target = Join-Path $dst $f
        $backup = Join-Path $bak $f
        if ((Test-Path -LiteralPath $target) -and -not (Test-Path -LiteralPath $backup))
        {
            Copy-Item -LiteralPath $target -Destination $backup -Force
            Write-Log ("BACKUP $f")
        }
    }

    Write-Log 'Stopping Audiosrv'
    Stop-Service -Name Audiosrv -Force
    Start-Sleep -Milliseconds 500
    if (Get-Process -Name audiodg -ErrorAction SilentlyContinue)
    {
        Stop-Process -Name audiodg -Force -ErrorAction SilentlyContinue
        Start-Sleep -Milliseconds 300
    }

    foreach ($f in $files)
    {
        Copy-Item -LiteralPath (Join-Path $src $f) -Destination (Join-Path $dst $f) -Force
        Write-Log ("COPIED $f")
    }

    Start-Service -Name Audiosrv
    Start-Sleep -Milliseconds 800
    Write-Log ("Audiosrv=" + (Get-Service -Name Audiosrv).Status)

    foreach ($f in $files)
    {
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $dst $f)).Hash.ToLower()
        Write-Log ("HASH $f $hash")
    }

    $player = New-Object System.Media.SoundPlayer (Join-Path $root 'test\tone_test.wav')
    $player.Play()
    Start-Sleep -Milliseconds 900
    $audio = Get-Process -Name audiodg -ErrorAction SilentlyContinue
    if ($audio)
    {
        Write-Log ("audiodg PID=" + $audio.Id + " Start=" + $audio.StartTime.ToString('o'))
        try
        {
            $modules = @($audio.Modules)
            Write-Log ("audiodg module count=" + $modules.Count)
            foreach ($module in $modules)
            {
                if ($module.ModuleName -match 'Equalizer|fftw|sndfile')
                {
                    Write-Log ("MODULE " + $module.ModuleName + " " + $module.FileName)
                }
            }
        }
        catch
        {
            Write-Log ("MODULE_ERR " + $_.Exception.Message)
        }
    }
    else
    {
        Write-Log 'audiodg not running'
    }
    Start-Sleep -Milliseconds 700
    $player.Stop()
    Write-Log 'RESULT SUCCESS'
}
catch
{
    Write-Log ("RESULT ERROR " + $_.Exception.Message)
}
