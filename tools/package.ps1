# Stage a distributable plugin archive and zip it into dist/.
#
# The archive layout is the one the Hex-Rays plugin manager expects
# (see https://docs.hex-rays.com/developer/publishing-plugins):
#
#   dist/doki-theme-1.0.0.zip
#   └── doki-theme/
#       ├── ida-plugin.json      # plugin manifest (root of the plugin dir)
#       ├── doki_theme.dll       # native plugin, next to the manifest
#       ├── doki-theme.png       # logo referenced by plugin.logoPath
#       ├── README.md            # per-plugin README (lint recommendation)
#       ├── LICENSE
#       └── libcurl*.dll         (only when -CurlDir is supplied)
#
# HCLI installs the directory that contains ida-plugin.json into
# $IDAUSR/plugins/<plugin.name>/, so the manifest, the DLL and the logo
# must all live in that one directory. IDA itself scans plugin
# directories recursively (depth limit 10), so the DLL next to the
# manifest is picked up from the installed subdirectory.
#
# The plugin name ("doki-theme") must match the directory name so the
# installed plugin directory matches the manifest's plugin.name.
#
# One archive per release. The binary is built against the oldest
# supported IDA SDK and stays valid for every IDA version in the range
# that ida-plugin.json declares, so the archive is not tied to a single
# IDA version. The CI matrix still compiles the plugin against every
# supported SDK to catch API drift early.
#
# Sticker and wallpaper assets are downloaded on demand from the
# doki-theme CDN (see src/doki/assets.cpp) and cached under
# $IDAUSR\doki-theme\cache\. They are NOT bundled in this package.
#
# Theme metadata is no longer a separate shipped file: the catalog is
# embedded into the plugin DLL at build time by CMake
# (see cmake/embed_file.cmake, DOKI_EMBED_CATALOG=ON).
#
# Flags:
#   -CurlDir <path>     : optional libcurl distribution root/bin to copy
#                         $env:DOKI_CURL_DIR.

param(
   [string]$Version = "1.0.0",
   [string]$DllPath = "",
   [string]$CurlDir = "",
   # IDA version this binary was built against, e.g. "9.2". It is not
   # written into the manifest: the packaged manifest declares the
   # supported IDA range (see ida-plugin.json) because one binary
   # serves every version in that range. The value is only used to
   # check that the build SDK is inside the declared range.
   [string]$IdaVersion = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

# True when $Version (e.g. "9.2") satisfies every clause of $Spec
# (e.g. ">=9.2,<=9.5"). Clauses are ANDed, like hcli's version specs.
function Test-IdaVersionInSpec {
  param([string]$Version, [string]$Spec)

  $parts = $Version.TrimStart('v').Split('.')
  $major = [int]$parts[0]
  $minor = if ($parts.Count -gt 1) { [int]$parts[1] } else { 0 }

  foreach ($clause in ($Spec -split ',')) {
    $c = $clause.Trim()
    if ($c -notmatch '^(>=|<=|==|>|<)?\s*v?(\d+)(?:\.(\d+))?$') {
      throw "cannot parse IDA version clause '$c' in spec '$Spec'"
    }
    $op   = if ($Matches[1]) { $Matches[1] } else { '==' }
    $cmaj = [int]$Matches[2]
    $cmin = if ($Matches[3]) { [int]$Matches[3] } else { 0 }
    $cmp  = if ($major -ne $cmaj) { $major - $cmaj } else { $minor - $cmin }
    $ok = $false
    if ($op -eq '>=') { $ok = ($cmp -ge 0) }
    elseif ($op -eq '<=') { $ok = ($cmp -le 0) }
    elseif ($op -eq '>') { $ok = ($cmp -gt 0) }
    elseif ($op -eq '<') { $ok = ($cmp -lt 0) }
    else { $ok = ($cmp -eq 0) }
    if (-not $ok) { return $false }
  }
  return $true
}

# The plugin directory name must equal plugin.name in ida-plugin.json:
# HCLI installs the manifest's directory as $IDAUSR/plugins/<plugin.name>/.
$manifest = Get-Content -LiteralPath (Join-Path $repoRoot "ida-plugin.json") -Raw | ConvertFrom-Json
$pluginName = $manifest.plugin.name

# The shipped archive serves every IDA version in the declared range, so
# the range must be a range: an exact pin collapses the plugin manager's
# per-version routing (and the plugin repository's compatibility display)
# back to a single IDA version.
$spec = [string]$manifest.plugin.idaVersions
if ($spec -notmatch '[<>]') {
  throw "ida-plugin.json declares idaVersions '$spec'; it must be a range such as '>=9.2,<=9.5'."
}
if ($IdaVersion -and -not (Test-IdaVersionInSpec -Version $IdaVersion -Spec $spec)) {
  throw "ida-plugin.json declares idaVersions '$spec', which does not cover the IDA version this build targets ($IdaVersion)."
}
$stage = Join-Path $repoRoot "dist\$pluginName"
# One archive per release: the binary serves every IDA version in the
# range declared by ida-plugin.json, so the archive is not tagged with
# an IDA version. HCLI hands this single archive to every user whose
# IDA version is in that range.
$zip = Join-Path $repoRoot "dist\$pluginName-$Version.zip"
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }

New-Item -ItemType Directory -Force $stage | Out-Null

# Resolve the DLL: explicit -DllPath wins, then well-known ida-cmake output
# locations in priority order (mirrors what CI verifies).
$dll = ""
if ($DllPath) {
    if (-not (Test-Path $DllPath)) { throw "-DllPath does not exist: $DllPath" }
    $dll = $DllPath
} else {
    $candidates = @()
    if ($env:IDASDK) {
        $candidates += (Join-Path $env:IDASDK "src\bin\plugins\doki_theme.dll")
    }
    $candidates += @(
        (Join-Path $repoRoot "build\output\plugins\doki_theme.dll"),
        (Join-Path $repoRoot "build\Release\doki_theme.dll"),
        (Join-Path $repoRoot "build\bin\plugins\doki_theme.dll")
    )
    $dll = $candidates | Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
}
if (-not $dll) { throw "doki_theme.dll not found - build first." }

Copy-Item $dll                                       $stage
Copy-Item (Join-Path $repoRoot "ida-plugin.json")    $stage

# Keep the packaged manifest in sync with the archive: the plugin version
# and the supported IDA version spec. The text is patched in place rather
# than re-serialized, so the file keeps its hand-written layout and
# ConvertTo-Json's "\u003e" escaping of the version spec.
$manifestPath = Join-Path $stage "ida-plugin.json"
try {
  $text = Get-Content -LiteralPath $manifestPath -Raw
  $text = [regex]::Replace($text, '("version"\s*:\s*)"[^"]*"', "`$1""$Version""")
  # plugin.idaVersions is left as declared in ida-plugin.json: the
  # archive serves every IDA version in that range.
  $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
  [System.IO.File]::WriteAllText($manifestPath, $text, $utf8NoBom)
} catch {
  throw "cannot update packaged ida-plugin.json: $($_.Exception.Message)"
}
Copy-Item (Join-Path $repoRoot "README.md")          $stage
Copy-Item (Join-Path $repoRoot "LICENSE")            $stage
Copy-Item (Join-Path $repoRoot "INSTALL.md")         $stage
# The logo referenced by plugin.logoPath must exist inside the archive
# (HCLI's validator rejects the archive otherwise).
if (Test-Path (Join-Path $repoRoot "assets\logo\doki-theme.png")) {
  Copy-Item (Join-Path $repoRoot "assets\logo\doki-theme.png") $stage
} else {
  throw "missing assets\logo\doki-theme.png (referenced by plugin.logoPath)."
}
# Keep attribution in the package even though bundled images are gone.
if (Test-Path (Join-Path $repoRoot "assets\ATTRIBUTION.md")) {
  Copy-Item (Join-Path $repoRoot "assets\ATTRIBUTION.md") `
            (Join-Path $stage "ATTRIBUTION.md")
}

# Optional libcurl runtime staging. Runtime asset downloads use libcurl
# dynamically instead of Qt Network, so Qt SSL support is not required.
if (-not $CurlDir) { $CurlDir = $env:DOKI_CURL_DIR }
if ($CurlDir -and (Test-Path $CurlDir)) {
  $curlRoots = @($CurlDir, (Join-Path $CurlDir "bin")) | Where-Object { Test-Path $_ }
  $patterns = @(
    "libcurl*.dll", "curl-ca-bundle.crt", "cacert.pem",
    "libssl-3*.dll", "libcrypto-3*.dll", "zlib*.dll", "zstd*.dll",
    "libssh2*.dll", "nghttp2*.dll", "brotli*.dll", "libidn2*.dll",
    "libunistring*.dll"
  )
  $copied = @{}
  foreach ($root in $curlRoots) {
    foreach ($pattern in $patterns) {
      foreach ($f in (Get-ChildItem -LiteralPath $root -File -Filter $pattern -ErrorAction SilentlyContinue)) {
        Copy-Item $f.FullName (Join-Path $stage $f.Name) -Force
        $copied[$f.Name] = $true
      }
    }
  }
  if ($copied.Count -gt 0) {
    Write-Output ("staged libcurl runtime ({0} file(s))" -f $copied.Count)
  } else {
    Write-Warning "CurlDir was provided but no libcurl runtime files were found."
  }
} else {
  Write-Warning 'no libcurl root provided (-CurlDir or $env:DOKI_CURL_DIR). Skipping libcurl staging.'
  Write-Warning "End users need libcurl with HTTPS/TLS support for runtime asset downloads, or can pre-warm the cache with tools\fetch_assets.ps1."
}

if (Test-Path $zip) { Remove-Item $zip }
# Prefer Windows' bsdtar: Compress-Archive stores backslash separators on
# Windows, which non-Windows ZIP readers treat as literal filename chars.
$tarExe = ""
if ($env:SystemRoot) {
  $tarExe = Join-Path $env:SystemRoot "System32\tar.exe"
}
$distDir = Split-Path -Parent $stage
if ($tarExe -and (Test-Path $tarExe)) {
  # Archive the plugin directory itself, so the manifest sits in a
  # <plugin.name>/ subdirectory like every other published plugin.
  $tarArgs = @('-a', '-c', '-f', $zip, '-C', $distDir, $pluginName)
  & $tarExe @tarArgs
  if ($LASTEXITCODE -ne 0) { throw "tar failed to create $zip (exit $LASTEXITCODE)" }
} else {
  Compress-Archive -Path $stage -DestinationPath $zip
}
Write-Output "packaged -> $zip"
Get-ChildItem $stage -Recurse -File | ForEach-Object { "  " + $_.FullName.Replace($distDir, "") }
