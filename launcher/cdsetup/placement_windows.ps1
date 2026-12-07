# The caller supplies literal source/target paths and switch values.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Console]::OutputEncoding = New-Object Text.UTF8Encoding($false)
$desktop = [Environment]::GetFolderPath('DesktopDirectory')
$programs = [Environment]::GetFolderPath('Programs')
$sharedDesktop = [Environment]::GetFolderPath('CommonDesktopDirectory')
$sharedPrograms = [Environment]::GetFolderPath('CommonPrograms')
$ws = New-Object -ComObject WScript.Shell
$icon = Join-Path $root 'recomp.ico'
function Find-GameLinks($folder, $recursive) {
    if (!$folder -or !(Test-Path -LiteralPath $folder -PathType Container)) { return }
    foreach ($file in (Get-ChildItem -LiteralPath $folder -Filter '*.lnk' -File -Recurse:$recursive -ErrorAction SilentlyContinue)) {
        try {
            $link = $ws.CreateShortcut($file.FullName)
            $target = $link.TargetPath
            if ($target -eq (Join-Path $root 'Red Alert 2 (recomp).cmd') -or $target -eq (Join-Path $root 'build-game\ra2.exe')) {
                $valid = if ($target -like '*.cmd') { Test-Path -LiteralPath $target -PathType Leaf } else {
                    $link.Arguments -match '(^|\s)--run(\s|$)' -and $link.WorkingDirectory -eq $root
                }
                [PSCustomObject]@{ File = $file.FullName; Current = ($valid -and ($link.IconLocation -replace ',\s*0$', '') -eq $icon -and (Test-Path -LiteralPath $icon -PathType Leaf)); Link = $link }
            } elseif ($source -ne $root -and ($target -eq (Join-Path $source 'Red Alert 2 (recomp).cmd') -or
                ($target -eq (Join-Path $source 'build-game\ra2.exe') -and $link.Arguments -match '(^|\s)--run(\s|$)'))) {
                [PSCustomObject]@{ File = $file.FullName; Current = $false; Link = $link }
            }
        } catch { continue }
    }
}
function Ensure-GameLink($folder, $common, $recursive, $apply) {
    $own = @(Find-GameLinks $folder $recursive)
    $all = @($own) + @(Find-GameLinks $common $recursive)
    if ($all | Where-Object Current) { return $false }
    if (!$apply) { return $true }
    if (!$folder) { throw 'Windows shortcut folder unavailable' }
    [void][IO.Directory]::CreateDirectory($folder)
    $exe = Join-Path $root 'build-game\ra2.exe'
    if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Build Red Alert 2 before creating shortcuts.' }
    if ($own.Count) {
        foreach ($entry in $own) {
            $link = $entry.Link
            if ($link.TargetPath -like '*.cmd' -and (Test-Path -LiteralPath (Join-Path $root 'Red Alert 2 (recomp).cmd'))) {
                $link.TargetPath = Join-Path $root 'Red Alert 2 (recomp).cmd'
            } else {
                $link.TargetPath = $exe
                if ($link.Arguments -notmatch '(^|\s)--run(\s|$)') { $link.Arguments = ('--run ' + $link.Arguments).TrimEnd() }
            }
            $link.WorkingDirectory = $root
            $link.IconLocation = "$icon,0"
            $link.Save()
        }
    } else {
        $name = 'Red Alert 2 Recomp'
        $path = Join-Path $folder "$name.lnk"
        for ($i = 2; (Test-Path -LiteralPath $path); $i++) { $path = Join-Path $folder "$name ($i).lnk" }
        $link = $ws.CreateShortcut($path)
        $link.TargetPath = $exe
        $link.Arguments = '--run'
        $link.WorkingDirectory = $root
        $link.IconLocation = "$icon,0"
        $link.Save()
    }
    return $false
}
if ($removeLinks) {
    $own = @(Find-GameLinks $desktop $false) + @(Find-GameLinks $programs $true)
    foreach ($entry in $own) { Remove-Item -LiteralPath $entry.File -ErrorAction Stop }
    return
}
@{
    desktop = Ensure-GameLink $desktop $sharedDesktop $false $writeDesktop
    menu = Ensure-GameLink $programs $sharedPrograms $true $writeMenu
} | ConvertTo-Json -Compress
