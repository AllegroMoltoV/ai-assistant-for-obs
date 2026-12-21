# Create a disposable portable OBS instance. No profile, collection or credential imports.
param(
    [Parameter(Mandatory)][string]$Root,
    [Parameter(Mandatory)][string]$Plugin,
    [ValidateSet("ja-JP","en-US")][string]$Language = "ja-JP",
    [string]$ObsInstall = "C:\Program Files\obs-studio"
)
$ErrorActionPreference = "Stop"
if (Test-Path -LiteralPath $Root) { throw "Choose a new test folder" }
$name = "ai-assistant-for-obs"
foreach ($file in @("$name.dll", "data/locale/$Language.ini")) {
    if (!(Test-Path -LiteralPath "$Plugin/$file" -PathType Leaf)) { throw "Missing $file" }
}
New-Item -ItemType Directory -Path $Root | Out-Null
foreach ($dir in @("bin","data","core")) {
    robocopy "$ObsInstall/$dir" "$Root/$dir" /E /XJ /NFL /NDL /NJH /NJS /NP /R:1 /W:1 /XF "$name.dll" /XD "$name" | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed: $LASTEXITCODE" }
}
New-Item -ItemType File "$Root/portable_mode.txt" | Out-Null
New-Item -ItemType Directory "$Root/plugins/$name" | Out-Null
Copy-Item -LiteralPath "$Plugin/$name.dll","$Plugin/data" -Destination "$Root/plugins/$name" -Recurse
$cfg = "$Root/config/obs-studio"
New-Item -ItemType Directory "$cfg/basic/scenes","$cfg/basic/profiles/Fixture" -Force | Out-Null
@"
[General]
Language=$Language
FirstRun=false
[Basic]
Profile=Fixture
ProfileDir=Fixture
SceneCollection=Fixture
SceneCollectionFile=Fixture.json
"@ | Set-Content "$cfg/user.ini" -Encoding ascii
@"
[General]
Name=Fixture
[Video]
BaseCX=640
BaseCY=360
OutputCX=640
OutputCY=360
[Audio]
SampleRate=48000
"@ | Set-Content "$cfg/basic/profiles/Fixture/basic.ini" -Encoding ascii
'{"name":"Fixture","current_scene":"Stage","current_program_scene":"Stage","sources":[{"name":"Stage","id":"scene","settings":{"items":[]}}]}' |
    Set-Content "$cfg/basic/scenes/Fixture.json" -Encoding ascii
exit 0
