# Downloads an ffmpeg build that works with YOUR NVIDIA driver and installs it as ffmpeg.exe.
# Tries a few versions (newest first), and keeps the first one whose h264_nvenc actually runs.
$ErrorActionPreference = 'Continue'
$ProgressPreference = 'SilentlyContinue'      # much faster downloads
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$modDir   = $PSScriptRoot
$where    = Join-Path $modDir 'noita_dir.txt'       # optional, see build.bat
$noita    = if ($env:NOITA_DIR) { $env:NOITA_DIR } elseif (Test-Path $where) { (Get-Content $where -TotalCount 1).Trim() } else { "${env:ProgramFiles(x86)}\Steam\steamapps\common\Noita" }
$noitaMod = Join-Path $noita 'mods\noita_capture'
$versions = @('7.1.1', '7.1', '7.0.1')
$tmp      = Join-Path $env:TEMP 'noita_capture_ffmpeg'
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

foreach ($v in $versions) {
    Write-Host ""
    Write-Host "Trying ffmpeg $v ..."
    $zip = Join-Path $tmp "ffmpeg-$v.zip"
    $dir = Join-Path $tmp "ffmpeg-$v"
    $url = "https://github.com/GyanD/codexffmpeg/releases/download/$v/ffmpeg-$v-essentials_build.zip"
    try {
        Invoke-WebRequest -Uri $url -OutFile $zip
        if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }
        Expand-Archive -Path $zip -DestinationPath $dir -Force
    } catch {
        Write-Host "  download or unzip failed: $($_.Exception.Message)"
        continue
    }

    $exe = Get-ChildItem -Path $dir -Recurse -Filter ffmpeg.exe | Select-Object -First 1
    if (-not $exe) { Write-Host "  no ffmpeg.exe inside that zip"; continue }

    & $exe.FullName -nostdin -hide_banner -loglevel error -f lavfi -i "color=c=black:s=256x256:d=0.2" -c:v h264_nvenc -f null - 2>$null
    if ($LASTEXITCODE -eq 0) {
        Copy-Item $exe.FullName (Join-Path $modDir 'ffmpeg.exe') -Force
        Write-Host "  OK. Installed ffmpeg $v to $modDir"
        if ((Test-Path $noitaMod) -and (Resolve-Path $noitaMod).Path -ne (Resolve-Path $modDir).Path) {
            try {
                Copy-Item $exe.FullName (Join-Path $noitaMod 'ffmpeg.exe') -Force
                Write-Host "  Also installed to $noitaMod"
            } catch {
                Write-Host "  Could not copy into the Noita mods folder: $($_.Exception.Message)"
            }
        }
        Write-Host ""
        Write-Host "Done. Restart Noita (the mod tests the encoder once per session), then press F10."
        exit 0
    }
    Write-Host "  h264_nvenc does not run with this build on your driver, trying the next one"
}

Write-Host ""
Write-Host "None of those builds could use your GPU encoder."
Write-Host "Update your NVIDIA driver, or just keep using the CPU fallback."
exit 1
