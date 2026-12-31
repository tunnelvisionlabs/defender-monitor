<#
Export development fit coupons, carrier, tray/seat parts, and reference views
with OpenSCAD 2021.01. Outputs go only to ignored hardware/mount/exports/.
No printer access.
#>
[CmdletBinding()]
param(
    [string]$OpenScad = 'C:/Program Files/OpenSCAD/openscad.com'
)

$ErrorActionPreference = 'Stop'
$cadPath = (Resolve-Path -LiteralPath $OpenScad).Path
$projectRoot = Split-Path $PSScriptRoot -Parent
$source = Join-Path $projectRoot 'hardware/mount/fork-fit.scad'
$output = Join-Path $projectRoot 'hardware/mount/exports'
$scratch = Join-Path ([IO.Path]::GetTempPath()) ('defender-fork-fit-' + [Guid]::NewGuid().ToString('N'))
$generated = @('fork-fit-4p3.stl', 'fork-fit-4p5.stl', 'fork-fit-4p7.stl', 'fork-fit-preview.png')
$referenceViews = @('assembly-reference-front.png', 'assembly-reference-side.png')
$pinFiles = @('pin-fit.stl', 'pin-fit-preview.png')
$trayFiles = @('tray-fit-bevel.stl', 'tray-fit-tray.stl', 'tray-fit-seat.stl', 'tray-fit-preview.png')
$anchorFiles = @('anchor-fit.stl', 'anchor-fit-preview.png')
$carrierFiles = @('carrier.stl', 'carrier-preview.png', 'carrier-front.png')
$copied = @('fork-fit.scad', 'fork-outline.scad', 'anchor-fit.scad', 'screw-anchor.scad', 'pin-fit.scad', 'locating-pin.scad', 'tray-fit.scad', 'display-tray.scad', 'measurements.scad', 'mount-layout.scad', 'assembly-reference.scad', 'carrier.scad')

New-Item -ItemType Directory -Force -Path $output | Out-Null
New-Item -ItemType Directory -Path $scratch | Out-Null
# OpenSCAD 2021.01's Boost path canonicalization failed on the workspace's
# filesystem with read_symlink("C:/dev"). A temporary copy avoids that failure
# without changing the editable source or the generated geometry.
foreach ($name in $copied) {
    Copy-Item -LiteralPath (Join-Path (Split-Path $source -Parent) $name) -Destination (Join-Path $scratch $name)
}
Push-Location $scratch
try {
    $trials = @(
        @{ Clearance = '0.2'; File = 'fork-fit-4p3.stl' },
        @{ Clearance = '0.4'; File = 'fork-fit-4p5.stl' },
        @{ Clearance = '0.6'; File = 'fork-fit-4p7.stl' }
    )
    foreach ($trial in $trials) {
        & $cadPath --hardwarnings --export-format binstl -D "slot_clearance=$($trial.Clearance)" -o $trial.File fork-fit.scad
        if ($LASTEXITCODE -ne 0) { throw "OpenSCAD failed to export $($trial.File)" }
    }
    & $cadPath --hardwarnings --render --projection ortho --autocenter --viewall --imgsize 1100,850 --camera '0,0,0,35,0,15,40' -o fork-fit-preview.png fork-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the preview' }
    & $cadPath --hardwarnings --projection ortho --autocenter --viewall --imgsize 1200,1000 --camera '0,0,0,0,0,0,220' -o assembly-reference-front.png assembly-reference.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the front reference' }
    & $cadPath --hardwarnings --projection ortho --autocenter --viewall --imgsize 1200,1000 --camera '0,0,0,60,0,35,260' -o assembly-reference-side.png assembly-reference.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the side reference' }
    & $cadPath --hardwarnings --export-format binstl -o pin-fit.stl pin-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to export the pin-fit keys' }
    & $cadPath --hardwarnings --render --projection ortho --autocenter --viewall --imgsize 1500,650 --camera '0,0,0,30,0,0,90' -o pin-fit-preview.png pin-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the pin-fit keys' }
    foreach ($trial in @(
        @{ Part = 0; File = 'tray-fit-bevel.stl' },
        @{ Part = 1; File = 'tray-fit-tray.stl' },
        @{ Part = 2; File = 'tray-fit-seat.stl' }
    )) {
        & $cadPath --hardwarnings --export-format binstl -D "part=$($trial.Part)" -o $trial.File tray-fit.scad
        if ($LASTEXITCODE -ne 0) { throw "OpenSCAD failed to export $($trial.File)" }
    }
    & $cadPath --hardwarnings --render --projection ortho --autocenter --viewall --imgsize 1200,850 --camera '0,0,0,35,0,15,180' -o tray-fit-preview.png tray-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the tray-fit pair' }
    & $cadPath --hardwarnings --export-format binstl -o anchor-fit.stl anchor-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to export the anchor-fit coupon' }
    & $cadPath --hardwarnings --render --projection ortho --autocenter --viewall --imgsize 1200,1000 --camera '0,0,0,55,0,35,140' -D 'print_orientation=false' -o anchor-fit-preview.png anchor-fit.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the anchor-fit coupon' }
    & $cadPath --hardwarnings --export-format binstl -o carrier.stl carrier.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to export the carrier' }
    & $cadPath --hardwarnings --projection ortho --autocenter --viewall --imgsize 1200,1000 --camera '0,0,0,55,0,35,220' -D 'print_orientation=false' -D 'show_reference=true' -o carrier-preview.png carrier.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the carrier' }
    & $cadPath --hardwarnings --projection ortho --autocenter --viewall --imgsize 1200,1000 --camera '0,0,0,0,0,0,220' -D 'print_orientation=false' -D 'show_reference=true' -o carrier-front.png carrier.scad
    if ($LASTEXITCODE -ne 0) { throw 'OpenSCAD failed to render the carrier front view' }
    # Copy only after every export succeeds, preserving previous outputs if an
    # earlier render fails. These are replaceable development artifacts.
    foreach ($name in ($generated + $referenceViews + $pinFiles + $trayFiles + $anchorFiles + $carrierFiles)) {
        Copy-Item -LiteralPath (Join-Path $scratch $name) -Destination (Join-Path $output $name) -Force
    }
} finally {
    Pop-Location
    foreach ($name in ($generated + $referenceViews + $pinFiles + $trayFiles + $anchorFiles + $carrierFiles + $copied)) {
        $path = Join-Path $scratch $name
        if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path }
    }
    # Nonrecursive: unexpected files are never swept up by cleanup.
    [IO.Directory]::Delete($scratch, $false)
}
