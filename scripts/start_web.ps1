param(
    [string]$HostAddr = "127.0.0.1",
    [int]$WsPort = 8765,
    [int]$WebPort = 3000,
    [switch]$Dev,
    [switch]$Rebuild,
    [switch]$NoBrowser,
    [switch]$CheckOnly
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RepoRoot "build"
$FrontendDir = Join-Path $RepoRoot "frontend"

function Write-Step([string]$Msg) {
    Write-Host "[GridFormLab] $Msg" -ForegroundColor Cyan
}

function Require-Command([string]$Name, [string]$Hint) {
    if (-not (Get-Command $Name -ErrorAction SilentlyContinue)) {
        throw "Required tool '$Name' was not found in PATH. $Hint"
    }
}

function Find-HybridDll {
    $candidates = @(
        (Join-Path $BuildDir "gridform_hybrid.dll"),
        (Join-Path $BuildDir "Release\gridform_hybrid.dll"),
        (Join-Path $BuildDir "Debug\gridform_hybrid.dll")
    )
    foreach ($p in $candidates) {
        if (Test-Path $p) { return $p }
    }
    return $null
}

function Test-PortInUse([string]$Addr, [int]$Port) {
    $client = New-Object System.Net.Sockets.TcpClient
    try {
        $iar = $client.BeginConnect($Addr, $Port, $null, $null)
        $connected = $iar.AsyncWaitHandle.WaitOne(250, $false)
        if ($connected) {
            $client.EndConnect($iar)
            return $true
        }
        return $false
    } catch {
        return $false
    } finally {
        $client.Close()
    }
}

function Wait-HttpOk([string]$Url, [int]$TimeoutSec, $Process) {
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        if ($Process -and $Process.HasExited) {
            throw "Process exited unexpectedly (code $($Process.ExitCode)) before $Url became ready."
        }
        try {
            $resp = Invoke-WebRequest -Uri $Url -UseBasicParsing -TimeoutSec 2 -ErrorAction Stop
            if ($resp.StatusCode -ge 200 -and $resp.StatusCode -lt 400) {
                return $true
            }
        } catch {
            Start-Sleep -Milliseconds 350
        }
    }
    return $false
}

function Stop-ProcessTree([int]$RootPid) {
    if ($RootPid -le 0) { return }
    try {
        & taskkill /PID $RootPid /T /F 2>$null | Out-Null
    } catch {
        Stop-Process -Id $RootPid -Force -ErrorAction SilentlyContinue
    }
}

# 1. Verify runtime prerequisites
Write-Step "Checking prerequisites (Python, Node.js, npm)..."
Require-Command "python" "Install Python 3.10+ from https://www.python.org/"
Require-Command "node" "Install Node.js 20+ from https://nodejs.org/"
Require-Command "npm" "Install Node.js 20+ (includes npm) from https://nodejs.org/"

# 2. Build C++17 + OpenMP Core if missing or -Rebuild requested
$dllPath = Find-HybridDll
if ($Rebuild -or -not $dllPath) {
    Write-Step "Building C++17/OpenMP hybrid core..."
    Require-Command "cmake" "Install CMake 3.20+ and a C++17 compiler (MinGW-w64 or MSVC)."
    $cmakeArgs = @("-S", $RepoRoot, "-B", $BuildDir, "-DCMAKE_BUILD_TYPE=Release")
    if (Get-Command "mingw32-make" -ErrorAction SilentlyContinue) {
        $cmakeArgs += @("-G", "MinGW Makefiles")
    } elseif (Get-Command "ninja" -ErrorAction SilentlyContinue) {
        $cmakeArgs += @("-G", "Ninja")
    }
    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed (exit $LASTEXITCODE)." }
    & cmake --build $BuildDir --config Release -j
    if ($LASTEXITCODE -ne 0) { throw "CMake build failed (exit $LASTEXITCODE)." }
    $dllPath = Find-HybridDll
    if (-not $dllPath) { throw "Build succeeded but gridform_hybrid.dll was not found under $BuildDir." }
}
Write-Host "  C++ Core   : $dllPath" -ForegroundColor DarkGray

# 3. Ensure Python SDK + numpy + websockets are available
$env:PYTHONPATH = "${RepoRoot};${RepoRoot}\python" + $(if ($env:PYTHONPATH) { ";$env:PYTHONPATH" } else { "" })
$prevEap = $ErrorActionPreference
$ErrorActionPreference = "Continue"
& python -c "import numpy, websockets, gfl_hybrid" *> $null
$pyReady = ($LASTEXITCODE -eq 0)
$ErrorActionPreference = $prevEap
if (-not $pyReady) {
    Write-Step "Installing Python dependencies (numpy, websockets, gfl_hybrid)..."
    & python -m pip install --upgrade numpy websockets
    if ($LASTEXITCODE -ne 0) { throw "Failed to install numpy/websockets." }
    & python -m pip install -e $RepoRoot --no-build-isolation --no-deps
    if ($LASTEXITCODE -ne 0) { throw "Failed to install local gfl_hybrid package." }
}

# 4. Install frontend dependencies if node_modules is absent
$nodeModules = Join-Path $FrontendDir "node_modules"
if (-not (Test-Path $nodeModules)) {
    Write-Step "Installing frontend packages (npm install)..."
    Push-Location $FrontendDir
    try {
        & npm install
        if ($LASTEXITCODE -ne 0) { throw "npm install failed (exit $LASTEXITCODE)." }
    } finally {
        Pop-Location
    }
}

# 5. Build Next.js production bundle unless -Dev
$buildIdFile = Join-Path $FrontendDir ".next\BUILD_ID"
if (-not $Dev -and ($Rebuild -or -not (Test-Path $buildIdFile))) {
    Write-Step "Building Next.js production bundle (npm run build)..."
    Push-Location $FrontendDir
    try {
        $env:NEXT_PUBLIC_WS_URL = "ws://${HostAddr}:${WsPort}/ws"
        & npm run build
        if ($LASTEXITCODE -ne 0) { throw "npm run build failed (exit $LASTEXITCODE)." }
    } finally {
        Pop-Location
    }
}

if ($CheckOnly) {
    Write-Host "[OK] All prerequisites, C++ core, Python SDK, and frontend build are ready." -ForegroundColor Green
    exit 0
}

# 6. Check ports before launch
if (Test-PortInUse $HostAddr $WsPort) {
    throw "Port $WsPort is already in use on $HostAddr. Close existing backend or pass -WsPort <port>."
}
if (Test-PortInUse $HostAddr $WebPort) {
    throw "Port $WebPort is already in use on $HostAddr. Close existing web server or pass -WebPort <port>."
}

$wsUrl = "ws://${HostAddr}:${WsPort}/ws"
$healthUrl = "http://${HostAddr}:${WsPort}/health"
$webUrl = "http://${HostAddr}:${WebPort}"
$entryUrl = "${webUrl}/simulation"

Write-Step "Starting Python WebSocket backend on $wsUrl ..."
$wsProc = Start-Process -FilePath "python" `
    -ArgumentList "-m", "backend.server", "--host", $HostAddr, "--port", "$WsPort" `
    -WorkingDirectory $RepoRoot `
    -NoNewWindow `
    -PassThru

$webProc = $null
try {
    if (-not (Wait-HttpOk $healthUrl 25 $wsProc)) {
        throw "Python WebSocket backend did not become healthy at $healthUrl within 25s."
    }
    Write-Host "  Backend OK : $healthUrl" -ForegroundColor Green

    $env:NEXT_PUBLIC_WS_URL = $wsUrl
    $npxCmd = if (Get-Command "npx.cmd" -ErrorAction SilentlyContinue) { "npx.cmd" } else { "npx" }
    $nextArgs = if ($Dev) {
        @("next", "dev", "--hostname", $HostAddr, "--port", "$WebPort")
    } else {
        @("next", "start", "--hostname", $HostAddr, "--port", "$WebPort")
    }

    Write-Step "Starting Next.js Web Studio on $webUrl ($(if ($Dev) { 'dev' } else { 'production' }))..."
    $webProc = Start-Process -FilePath $npxCmd `
        -ArgumentList $nextArgs `
        -WorkingDirectory $FrontendDir `
        -NoNewWindow `
        -PassThru

    if (-not (Wait-HttpOk $webUrl 40 $webProc)) {
        throw "Next.js frontend did not respond at $webUrl within 40s."
    }

    Write-Host ""
    Write-Host "============================================================" -ForegroundColor Green
    Write-Host "  GridFormLab-Hybrid Web Studio is RUNNING" -ForegroundColor Green
    Write-Host "  Web Studio : $entryUrl" -ForegroundColor White
    Write-Host "  Overview   : $webUrl/" -ForegroundColor DarkGray
    Write-Host "  Power Flow : $webUrl/power-flow" -ForegroundColor DarkGray
    Write-Host "  Ratio Lab  : $webUrl/ratio-analysis" -ForegroundColor DarkGray
    Write-Host "  Cases      : $webUrl/cases" -ForegroundColor DarkGray
    Write-Host "  Backend WS : $wsUrl" -ForegroundColor DarkGray
    Write-Host "  Press Ctrl+C in this window to stop both servers cleanly." -ForegroundColor Yellow
    Write-Host "============================================================" -ForegroundColor Green
    Write-Host ""

    if (-not $NoBrowser) {
        Start-Process $entryUrl
    }

    while (-not $wsProc.HasExited -and -not $webProc.HasExited) {
        Start-Sleep -Milliseconds 500
    }
    if ($wsProc.HasExited) {
        Write-Host "[WARN] Backend process exited (code $($wsProc.ExitCode))." -ForegroundColor Yellow
    }
    if ($webProc.HasExited) {
        Write-Host "[WARN] Frontend process exited (code $($webProc.ExitCode))." -ForegroundColor Yellow
    }
}
finally {
    Write-Host ""
    Write-Step "Shutting down GridFormLab-Hybrid servers..."
    if ($webProc -and -not $webProc.HasExited) {
        Stop-ProcessTree $webProc.Id
    }
    if ($wsProc -and -not $wsProc.HasExited) {
        Stop-ProcessTree $wsProc.Id
    }
    Write-Host "[GridFormLab] Stopped cleanly." -ForegroundColor Green
}
