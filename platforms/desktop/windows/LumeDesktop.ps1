# Lume Desktop App for Windows 10/11
# Zero-dependency native PowerShell loopback server + Edge/Chrome App Window fallback
# when Python/Tkinter is not installed on the Windows host.

$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$WebDir = Join-Path $Here "web"
if (-not (Test-Path (Join-Path $WebDir "index.html"))) {
    $WebDir = Join-Path (Split-Path -Parent (Split-Path -Parent $Here)) "web"
}
if (-not (Test-Path (Join-Path $WebDir "index.html"))) {
    $WebDir = Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $Here))) "platforms\web"
}

$tcp = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$tcp.Start()
$Port = $tcp.LocalEndpoint.Port
$tcp.Stop()

$Prefix = "http://127.0.0.1:$Port/"
$MimeMap = @{
    ".html" = "text/html; charset=utf-8"
    ".js"   = "application/javascript; charset=utf-8"
    ".css"  = "text/css; charset=utf-8"
    ".json" = "application/json; charset=utf-8"
    ".svg"  = "image/svg+xml"
    ".png"  = "image/png"
    ".ico"  = "image/x-icon"
}

$listener = [System.Net.HttpListener]::new()
$listener.Prefixes.Add($Prefix)
$listener.Start()

$Runspace = [runspacefactory]::CreateRunspace()
$Runspace.Open()
$PS = [powershell]::Create()
$PS.Runspace = $Runspace
[void]$PS.AddScript({
    param($listener, $WebDir, $MimeMap)
    $rootFull = [System.IO.Path]::GetFullPath($WebDir)
    while ($listener.IsListening) {
        try { $ctx = $listener.GetContext() } catch { break }
        $rel = [System.Uri]::UnescapeDataString($ctx.Request.Url.AbsolutePath).TrimStart('/')
        if ($rel -eq "") { $rel = "index.html" }
        $cand = [System.IO.Path]::GetFullPath((Join-Path $rootFull $rel))
        if ($cand.StartsWith($rootFull, [System.StringComparison]::OrdinalIgnoreCase) -and (Test-Path $cand -PathType Leaf)) {
            $ext = [System.IO.Path]::GetExtension($cand).ToLowerInvariant()
            $ctx.Response.ContentType = if ($MimeMap.ContainsKey($ext)) { $MimeMap[$ext] } else { "application/octet-stream" }
            $bytes = [System.IO.File]::ReadAllBytes($cand)
            $ctx.Response.ContentLength64 = $bytes.Length
            $ctx.Response.OutputStream.Write($bytes, 0, $bytes.Length)
        } else {
            $ctx.Response.StatusCode = 404
        }
        $ctx.Response.Close()
    }
}).AddArgument($listener).AddArgument($WebDir).AddArgument($MimeMap)
$Handle = $PS.BeginInvoke()

$EdgeCandidates = @(
    "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe",
    "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe",
    "$env:ProgramFiles\Google\Chrome\Application\chrome.exe"
)
$Browser = $EdgeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if ($Browser) {
    $Proc = Start-Process -FilePath $Browser -ArgumentList "--app=$Prefix --window-size=940,700" -PassThru
    $Proc.WaitForExit()
} else {
    Start-Process $Prefix
    Start-Sleep -Seconds 3600
}

$listener.Stop()
$PS.Dispose()
$Runspace.Close()
