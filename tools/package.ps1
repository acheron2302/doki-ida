# Stage a distributable plugin archive and zip it into dist/.
#
# The archive layout is the one the Hex-Rays plugin manager expects
# (see https://docs.hex-rays.com/developer/publishing-plugins):
#
#   dist/doki-theme-ida9.4-1.0.0.zip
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
   # IDA version this build targets, e.g. "9.2". It becomes the
   # plugin.idaVersions spec of the packaged manifest: the Qt ABI the
   # plugin links against differs between IDA releases, so each IDA
   # version needs its own build and its own archive.
   [string]$IdaVersion = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

# The plugin directory name must equal plugin.name in ida-plugin.json:
# HCLI installs the manifest's directory as $IDAUSR/plugins/<plugin.name>/.
$manifest = Get-Content -LiteralPath (Join-Path $repoRoot "ida-plugin.json") -Raw | ConvertFrom-Json
$pluginName = $manifest.plugin.name
$stage = Join-Path $repoRoot "dist\$pluginName"
# One archive per supported IDA version: the plugin links against IDA's
# Qt, whose ABI changes between IDA releases, so each IDA version needs
# its own build. HCLI picks the archive matching the user's IDA version.
$suffix = if ($IdaVersion) { "-ida$IdaVersion" } else { "" }
$zip   = Join-Path $repoRoot "dist\$pluginName$suffix-$Version.zip"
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
  if ($IdaVersion) {
    # Pin the spec to the IDA version this binary was built against: the
    # Qt ABI the plugin links against differs between IDA releases.
    $text = [regex]::Replace($text, '("idaVersions"\s*:\s*)"[^"]*"', "`$1""==$IdaVersion""")
  }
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
