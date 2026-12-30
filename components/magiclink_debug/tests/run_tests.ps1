param([string]$Compiler = 'gcc')
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$copy = Join-Path $env:TEMP 'magiclink_rtt_source.c'
$poll = Join-Path $env:TEMP 'magiclink_rtt_poll.exe'
$valid = Join-Path $env:TEMP 'magiclink_rtt_validation.exe'
Copy-Item (Join-Path $here '../farpatch/blackmagic/src/rtt.c') $copy -Force
& $Compiler -std=c11 -Wall -Wextra -Werror (Join-Path $here 'rtt_validation_test.c') -o $valid
if ($LASTEXITCODE -ne 0) { throw 'RTT validation test compilation failed' }
& $valid
if ($LASTEXITCODE -ne 0) { throw 'RTT validation test failed' }
& $Compiler -std=c11 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter "-I$here/mocks" "-I$here/../farpatch/blackmagic/src/include" (Join-Path $here 'rtt_poll_test.c') $copy -o $poll
if ($LASTEXITCODE -ne 0) { throw 'RTT poll test compilation failed' }
& $poll
if ($LASTEXITCODE -ne 0) { throw 'RTT poll test failed' }

$backend = Join-Path $env:TEMP 'magiclink_rtt_backend.exe'
& $Compiler -std=c11 -Wall -Wextra -Wno-unused-function -Wno-unused-parameter "-I$here/mocks" "-I$here/../include" "-I$here/../farpatch/blackmagic/src/include" (Join-Path $here 'rtt_backend_test.c') (Join-Path $here '../farpatch_rtt.c') $copy -o $backend
if ($LASTEXITCODE -ne 0) { throw 'RTT backend test compilation failed' }
& $backend
if ($LASTEXITCODE -ne 0) { throw 'RTT backend test failed' }
