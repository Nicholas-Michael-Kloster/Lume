# Create Windows Start Menu and Desktop shortcuts for Lume with the Lume GEM .ico icon
$ErrorActionPreference = "Stop"
$Here = Split-Path -Parent $MyInvocation.MyCommand.Path
$Launcher = Join-Path $Here "Launch Lume.bat"
$IconPath = Join-Path $Here "assets\lume-icon.ico"
if (-not (Test-Path $IconPath)) {
    $IconPath = Join-Path (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $Here))) "assets\lume-icon.ico"
}

$WshShell = New-Object -ComObject WScript.Shell
$Targets = @(
    (Join-Path ([Environment]::GetFolderPath("Desktop")) "Lume.lnk"),
    (Join-Path ([Environment]::GetFolderPath("Programs")) "Lume.lnk")
)
foreach ($LnkPath in $Targets) {
    $Shortcut = $WshShell.CreateShortcut($LnkPath)
    $Shortcut.TargetPath = $Launcher
    $Shortcut.WorkingDirectory = $Here
    $Shortcut.Description = "Lume 1.0 - Neural Voice Reader & 5-Band Equalizer Studio"
    if (Test-Path $IconPath) {
        $Shortcut.IconLocation = "$IconPath,0"
    }
    $Shortcut.Save()
}
Write-Host "Installed Lume Desktop & Start Menu shortcuts with Lume GEM icon."
