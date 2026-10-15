param([string]$Target = "fk_modelview")
# Builds a target in the viewer's own build dir and prints only the diagnostics (full log in <build dir>\last_build.log).
$ps = "$env:LOCALAPPDATA\Temp\ps"
$log = "$ps\fbkmv\last_build.log"
python port/tools/pcbuild.py --build-dir "$ps\fbkmv" build $Target *> $log
$code = $LASTEXITCODE
Get-Content $log | Select-String -Pattern "error:|error LNK|undefined symbol|fatal error|unresolved external" | ForEach-Object { $_.Line.Trim() } | Select-Object -Unique | Select-Object -First 60
Get-Content $log | Select-Object -Last 2
"exit code $code"
