$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$compiler = (Get-Command g++ -CommandType Application).Source
$output = Join-Path $projectRoot 'build/host-tests'
New-Item -ItemType Directory -Force $output | Out-Null

Push-Location -LiteralPath (Join-Path $projectRoot 'ats-mini')
try {
    foreach ($suffix in @('', 'Adhoc', 'Kenwood', 'FmDx')) {
        $test = "TestParser$suffix"
        $sources = @("tests/$test.cpp", 'Parser.cpp')
        if ($suffix) { $sources += "Parser$suffix.cpp" }
        $exe = Join-Path $output "$test.exe"
        & $compiler -std=c++11 -Wall -Wextra -UNDEBUG @sources -o $exe
        if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $test." }
        & $exe
        if ($LASTEXITCODE -ne 0) { throw "$test failed." }
        Write-Host "PASS $test"
    }
} finally {
    Pop-Location
}
