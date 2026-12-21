# Run in a separate PowerShell process. The journey sends fixture requests to OpenAI.
param(
    [Parameter(Mandatory)][string]$Root,
    [Parameter(Mandatory)][string]$Plugin,
    [Parameter(Mandatory)][string]$Examples,
    [Parameter(Mandatory)][string]$Tools,
    [ValidateSet("ja-JP","en-US")][string]$Language="ja-JP",
    [string]$EnvFile
)
$ErrorActionPreference = "Stop"
if ($EnvFile -and $Language -ne "ja-JP") { throw "Use Japanese for the selection journey" }
& "$PSScriptRoot/setup-portable.ps1" -Root $Root -Plugin $Plugin -Language $Language
$Root = (Resolve-Path -LiteralPath $Root).Path
$bin = "$Root\bin\64bit"
$cfg = "$Root\config\obs-studio"
$name = "ai-assistant-for-obs"
$key = "$cfg\plugin_config\$name\api-key.bin"
$hash = (Get-FileHash "$Plugin\$name.dll").Hash
$expected = "$Root\plugins\$name\$name.dll"
$body = (Select-String -LiteralPath "$Plugin/data/locale/$Language.ini" -Pattern '^Help.Body=').Line.Substring(10).Trim('"').Replace('\n', [string][char]10)
foreach ($example in @("simple-gradient-stripes","audio-ambigeometry")) {
    Copy-Item -LiteralPath "$Examples\$example" -Destination "$Root/plugins/" -Recurse
}
New-Item -ItemType Directory "$Root/plugins/aia-e2e" | Out-Null
Copy-Item -LiteralPath "$Tools/aia-e2e.dll" -Destination "$Root/plugins/aia-e2e/"
$env:OBS_PLUGINS_PATH=$env:OBS_PLUGINS_PATH_64=$env:OBS_PLUGINS_DATA_PATH=$null
$env:PATH="$bin;$env:PATH"
$env:AIA_E2E_ROOT=$Root
function Invoke-Fixture([string]$Mode) {
    $env:AIA_E2E_MODE=$Mode
    $obs = Start-Process -FilePath "$bin\obs64.exe" -WorkingDirectory $bin -WindowStyle Hidden -PassThru -ArgumentList '--portable','--multi','--disable-updater','--disable-shutdown-check'
    $verified=$false
    try {
        $until=(Get-Date).AddSeconds(180)
        while (!$obs.WaitForExit(250)) {
            if ((Get-Date) -gt $until) { throw "OBS timeout" }
            if (!$verified) {
                $obs.Refresh()
                foreach ($dll in $obs.Modules) {
                    if ($dll.ModuleName -ne "$name.dll") { continue }
                    if ($dll.FileName -ne $expected -or (Get-FileHash $dll.FileName).Hash -ne $hash) { throw "Unexpected DLL" }
                    $verified=$true
                }
            }
        }
        if (!$verified -or $obs.ExitCode -ne 0) { throw "OBS process or module failed" }
    } finally {
        if (!$obs.HasExited -and $obs.Path -eq "$bin\obs64.exe") { $obs.Kill(); $obs.WaitForExit() }
    }
    $data = Get-Content -LiteralPath "$Root/result.json" -Raw -Encoding utf8 | ConvertFrom-Json
    Move-Item -LiteralPath "$Root/result.json" -Destination "$Root/$Mode.json"
    foreach ($log in (Get-ChildItem "$cfg/logs/*.txt")) {
        $raw=[IO.File]::ReadAllText($log.FullName)
        if ($raw -match 'canary21|sk-proj-' -or ($token -and $raw.Contains($token))) { throw "Sensitive log" }
    }
    if ($data.help -cne $body) { throw "Unexpected help" }
    $data.PSObject.Properties.Remove("help")
    $data | ConvertTo-Json -Depth 6
    if ($Mode -ne "journey") {
        if ($data.scene.unexpected -or $data.status -ne "help") { throw "Help failed" }
        if ($Mode -eq "empty" -and $data.scene.PSObject.Properties.Name) { throw "Expected empty scene" }
        if ($Mode -eq "restart" -and ($data.scene.count -ne 4 -or $data.scene.logging)) { throw "Restart failed" }
        return
    }
    $s=$data.start
    if (!$data.cancel -or !$data.rejected -or $s.count -ne 4 -or $s.logging -or !$s.playing -or
        $s.image_source.width -ne 100 -or $s.image_source.height -ne 60 -or
        $s.image_source.x -ne 270 -or $s.image_source.y -ne 150 -or
        !$s.image_source.visible -or !$s.audio_ambigeometry_source.visible -or !$s.simple_gradient_stripes_source.visible -or
        $s.simple_gradient_stripes_source.width -ne 640 -or $s.simple_gradient_stripes_source.height -ne 360 -or
        $s.image_source.layer -le $s.audio_ambigeometry_source.layer -or
        $s.audio_ambigeometry_source.layer -le $s.simple_gradient_stripes_source.layer -or
        $s.speed -ne 137 -or $s.shapes -ne 8 -or $s.pixels -le 0 -or
        $data.end.playing -or $data.end.pixels -ne 0) { throw "Unexpected journey result" }
}
"Locale=$Language SHA256=$hash"
Invoke-Fixture empty
if ($EnvFile) {
    if (Test-Path -LiteralPath $key) { throw "Unexpected existing credential" }
    $token = ([IO.File]::ReadAllLines((Resolve-Path $EnvFile).Path) -match '^OPENAI_API_KEY=')[0].Substring(15).Trim()
    if (!$token) { throw "Missing test credential" }
    try {
        & "$Tools/aia-model-eval.exe" save-key $EnvFile "$cfg/plugin_config/$name"
        if ($LASTEXITCODE -ne 0) { throw "save-key failed" }
        Invoke-Fixture journey
    } finally {
        if (Test-Path -LiteralPath $key) { Remove-Item -LiteralPath $key }
    }
    Invoke-Fixture restart
}
exit 0
