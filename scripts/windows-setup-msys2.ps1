<#
.SYNOPSIS
    Sets up MSYS2 (UCRT64) with everything needed to build VICE's Windows
    release zips (GTK3 and SDL2) with HardSID USB support.

.DESCRIPTION
    1. Installs MSYS2 with winget, if it isn't there yet.
    2. Updates MSYS2 (twice: the first round may update the core and end the
       shell).
    3. Installs the build packages: the ones VICE's release workflow uses
       (.github/workflows/make-release.yml, UCRT64), plus what HardSID USB and
       a current MSYS2 need on top (libusb, libieee1284, flex, bison, dos2unix,
       texinfo, ...).

    Safe to run again: installed packages are skipped (pacman --needed).

    UCRT64, not MINGW64: the MINGW64 repository no longer has libusb, xa65 or
    libieee1284. VICE's own release builds use UCRT64 too.

    Then build with scripts/windows-release.sh (see its header).

.PARAMETER MsysRoot
    Where MSYS2 is or goes. Default: C:\msys64 (winget's default).

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File scripts\windows-setup-msys2.ps1
#>
param(
    [string]$MsysRoot = 'C:\msys64'
)

$ErrorActionPreference = 'Stop'

$bash = Join-Path $MsysRoot 'usr\bin\bash.exe'

# 1. MSYS2
if (-not (Test-Path $bash)) {
    if ($MsysRoot -ne 'C:\msys64') {
        throw "No MSYS2 at $MsysRoot. Install it there first (https://www.msys2.org), or leave -MsysRoot out to install it to C:\msys64."
    }
    if (-not (Get-Command winget -ErrorAction SilentlyContinue)) {
        throw 'MSYS2 is not installed and winget is not available. Install MSYS2 from https://www.msys2.org and run this again.'
    }
    Write-Host '== Installing MSYS2 with winget'
    winget install --id MSYS2.MSYS2 -e --accept-source-agreements --accept-package-agreements --silent
    if (-not (Test-Path $bash)) {
        throw "winget finished, but $bash is not there."
    }
} else {
    Write-Host "== MSYS2 found at $MsysRoot"
}

# Run a command in an MSYS2 UCRT64 login shell. It goes through a script file:
# Windows PowerShell 5.1 drops the double quotes in arguments to native
# programs, which would break "bash -lc <command>".
function Invoke-Msys([string]$cmd) {
    $env:MSYSTEM = 'UCRT64'
    $env:CHERE_INVOKING = '1'
    $script = [System.IO.Path]::GetTempFileName()
    try {
        # LF line endings, no BOM
        [System.IO.File]::WriteAllText($script, ($cmd -replace "`r`n", "`n") + "`n",
                                       (New-Object System.Text.UTF8Encoding $false))
        # Out-Host: the output to the console, not into the return value
        & $bash -l ($script -replace '\\', '/') | Out-Host
        return $LASTEXITCODE
    } finally {
        Remove-Item $script -ErrorAction SilentlyContinue
    }
}

# 2. Update. The first round may update pacman and the MSYS2 runtime and then
# end its own shell (non-zero exit), so its status isn't checked; the second
# one must succeed.
Write-Host '== Updating MSYS2 (1/2)'
$null = Invoke-Msys 'pacman -Syuu --noconfirm'
Write-Host '== Updating MSYS2 (2/2)'
if ((Invoke-Msys 'pacman -Syuu --noconfirm') -ne 0) {
    throw 'pacman -Syuu failed.'
}

# 3. Packages
$msysPackages = @(
    'autotools', 'base-devel', 'git', 'p7zip', 'unzip', 'zip',
    # configure needs these; base-devel no longer brings flex and bison
    'flex', 'bison', 'dos2unix', 'iconv', 'texinfo'
)
$ucrtPackages = @(
    'toolchain', 'pkgconf', 'ntldd', 'icoutils', 'xa65', 'iconv', 'unzip',
    # UIs
    # SDL2 by its real package names: "SDL2" is also the name of an old, real
    # SDL2 package (2.32.10, 2025) that conflicts with sdl2-compat, the one
    # sdl2-image depends on. sdl2-compat loads SDL3.dll at run time; the
    # bindist script copies it (patches/bindist-sdl2-compat-sdl3.md).
    'gtk3', 'glew', 'sdl2-compat', 'sdl2-image',
    # what the release configure options (build/github-actions/build-shared.sh) ask for
    'curl', 'flac', 'giflib', 'lame', 'libvorbis', 'mpg123', 'portaudio',
    'libpng', 'libpcap', 'libieee1284', 'zlib',
    # HardSID USB (and USBSID-Pico)
    'libusb'
) | ForEach-Object { "mingw-w64-ucrt-x86_64-$_" }

Write-Host '== Installing build packages'
$all = ($msysPackages + $ucrtPackages) -join ' '
if ((Invoke-Msys "pacman -S --noconfirm --needed $all") -ne 0) {
    throw 'Installing the packages failed.'
}

# Check the tools configure and the bindist scripts look for.
Write-Host '== Checking'
$check = 'for t in gcc pkg-config flex bison makeinfo dos2unix iconv xa icotool ntldd zip unzip git; do ' +
         'command -v $t >/dev/null || { echo "missing: $t"; exit 1; }; done; ' +
         'pkg-config --exists libusb-1.0 gtk+-3.0 sdl2 || { echo "missing: pkg-config modules"; exit 1; }; ' +
         'echo "gcc $(gcc -dumpversion), libusb $(pkg-config --modversion libusb-1.0), GTK $(pkg-config --modversion gtk+-3.0), SDL2 $(pkg-config --modversion sdl2)"'
if ((Invoke-Msys $check) -ne 0) {
    throw 'Some tools are missing (see above).'
}

Write-Host ''
Write-Host 'Done. To build the release zips, in an "MSYS2 UCRT64" shell, from the repository:'
Write-Host '    scripts/windows-release.sh'
