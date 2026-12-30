# Analyze the original images with Ghidra on Windows after the matching builds.
[CmdletBinding()]
param(
    [ValidateSet('bootloader','main-ode','apploader','main','payload','backup','remote')]
    [string[]] $Images = @('bootloader','main-ode','backup','remote'),
    [string] $Ghidra = $env:GHIDRA_HOME,
    [string] $JavaHome = $env:JAVA_HOME,
    [ValidatePattern('^[a-zA-Z0-9_-][a-zA-Z0-9_.-]*$')]
    [string] $Project = 'flippydrive',
    [switch] $Overwrite
)
$ErrorActionPreference = 'Stop'
if (!$Ghidra) { throw 'Set GHIDRA_HOME or pass -Ghidra with the Ghidra installation directory.' }
if ($JavaHome) {
    $env:JAVA_HOME = $JavaHome
    $env:PATH = "$JavaHome\bin;$env:PATH"
}
$headless = (Resolve-Path -LiteralPath "$Ghidra\support\analyzeHeadless.bat").Path
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $importOptions = @()
    if ($Overwrite) {
        $importOptions = @('-overwrite')
    } else {
        $existing = @("ghidra/$Project.gpr", "ghidra/$Project.rep")
        foreach ($name in $Images) {
            $image = if ($name -in 'bootloader','main-ode') { $name } else { "gc-$name" }
            $existing += "decomp/$image"
        }
        foreach ($path in $existing) {
            if (Test-Path -LiteralPath $path) {
                throw "Preserving $path. Back up manual edits before using -Overwrite."
            }
        }
    }
    New-Item -ItemType Directory -Force -Path ghidra,decomp | Out-Null
    foreach ($name in $Images) {
        if ($name -in 'bootloader','main-ode') {
            $image = $name
            $base = if ($name -eq 'bootloader') { '0x10000000' } else { '0x10080000' }
            $file = "original/extracted/flippydrive-$name.bin"
            $options = @('-loader','BinaryLoader','-loader-baseAddr',$base,'-processor','ARM:LE:32:Cortex')
            $setup = 'FdSetup.java'
            if (!(Test-Path -LiteralPath "syms/$image.lib.tsv")) { throw "Run tools/match_libs.sh before importing $name" }
        } else {
            $image = "gc-$name"
            $file = "original/extracted/gc/$name.elf"
            if ($name -in 'backup','remote') {
                python -I tools/dol2elf.py "original/extracted/$name.dol" $file
                if ($LASTEXITCODE) { throw "Failed to wrap $name.dol" }
            }
            $options = @('-processor','PowerPC:BE:32:default')
            $setup = 'GcSetup.java'
        }
        & $headless "$PWD\ghidra" $Project @importOptions -import "$PWD\$file" @options `
            -scriptPath "$PWD\tools\ghidra" -preScript $setup "$PWD\syms\$image.lib.tsv" `
            -postScript FdExport.java "$PWD\decomp\$image"
        if ($LASTEXITCODE -or !(Test-Path -LiteralPath "decomp/$image/app.c")) {
            throw "Could not analyze $name"
        }
    }
} finally {
    Pop-Location
}
