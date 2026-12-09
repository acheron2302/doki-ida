# Generate the IDA theme catalog from the snapshotted upstream
# doki-master-theme definitions.
#
# Input  : third_party/doki-master-theme/definitions/**/*.master.definition.json
# Output : generated/theme_catalog.json
#
# The catalog is the single runtime source of truth: the plugin loads
# the catalog instead of scanning a per-theme definitions/ folder at
# startup. See .kilo/plans/build-themes-from-upstream-install.md.
#
# Sticker / wallpaper CDN paths follow the upstream convention from
# doki-build-source's resolveStickerPath():
#   - sticker : stickers/vscode/<dir-of-def-json>/<stickers.default.name>
#               e.g.  reZero/rem/rem.master.definition.json + rem.png
#                  => stickers/vscode/reZero/rem/rem.png
#               e.g.  franxx/zeroTwo/obsidian/zero.two.obsidian.master.definition.json
#                  + zero_two_obsidian.png
#                  => stickers/vscode/franxx/zeroTwo/obsidian/zero_two_obsidian.png
#   - wallpaper: backgrounds/wallpapers/transparent/<stickers.default.name>
#               (the transparent variant lets the palette show through).
#
# Determinism: stable sort by (group, displayName, name, id); stable
# key order in every emitted object; no wall-clock timestamps unless
# -IncludeTimestamps is passed (useful for local debugging only).
#
# Exit codes: 0 on success, 1 if any theme is rejected (see skips[]).

param(
    [string]$DefinitionsDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "third_party\doki-master-theme\definitions"),
    [string]$OutputPath     = (Join-Path (Split-Path -Parent $PSScriptRoot) "generated\theme_catalog.json"),
    [string]$UpstreamRef    = "",
    [string]$LocalDefinitionsDir = (Join-Path (Split-Path -Parent $PSScriptRoot) "definitions"),
    [switch]$IncludeTimestamps
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

# Locate the UPSTREAM_PIN.json (written by fetch_upstream.ps1) so the
# generated catalog can self-document its upstream ref.
if (-not $UpstreamRef) {
    $pinPath = Join-Path (Split-Path -Parent $DefinitionsDir) "UPSTREAM_PIN.json"
    if (Test-Path $pinPath) {
        $pin = Get-Content -LiteralPath $pinPath -Raw | ConvertFrom-Json
        $UpstreamRef = $pin.ref
    }
}

if (-not (Test-Path $DefinitionsDir)) {
    throw "definitions dir not found: $DefinitionsDir (run tools\fetch_upstream.ps1 first)"
}

# Emit a deterministic object: PSCustomObject -> ordered hashtable -> ordered PSCustomObject
# so that field order is stable across runs (which is what makes the
# output byte-stable and CI diffs reviewable).
function OrderedObject {
    param([hashtable]$Table)
    $ordered = [ordered]@{}
    foreach ($k in $Table.Keys) { $ordered[$k] = $Table[$k] }
    return [pscustomobject]$ordered
}

# Computes the upstream sticker path from a definition's relative path
# and its stickers.default.name. Mirrors resolveStickerPath() from
# doki-build-source: parent dir of the JSON + sticker file name, with
# the leading "definitions/" prefix stripped.
function Get-StickerPath {
    param([string]$RelJsonPath, [string]$StickerName)
    # $RelJsonPath is e.g. "reZero\rem\rem.master.definition.json" on
    # Windows. Normalize to forward slashes and strip the basename.
    $norm = ($RelJsonPath -replace "\\", "/")
    $idx = $norm.LastIndexOf("/")
    if ($idx -lt 0) { $dir = "" } else { $dir = $norm.Substring(0, $idx) }
    if ($dir.Length -gt 0) {
        return "stickers/vscode/$dir/$StickerName"
    }
    return "stickers/vscode/$StickerName"
}

# Stable sort: (group, displayName, name, id), all ordinal case-insensitive.
function Compare-Theme {
    param($a, $b)
    foreach ($k in "group","displayName","name","id") {
        $x = [string]$a.$k
        $y = [string]$b.$k
        $c = [string]::Compare($x, $y, $true)  # case-insensitive ordinal
        if ($c -ne 0) { return $c }
    }
    return 0
}

$entries = @()
$skipped = @()
$deduped = @()
$seenIds = @{}

# Scan order: upstream snapshot first, then repo-local definitions. A local
# definition whose id already exists upstream is dropped (upstream wins), so
# re-running the generator never shadows a pinned theme. Local definitions
# may omit the stickers block entirely (pure palette themes such as the
# bundled Monokai Light); artwork they do declare must carry an explicit
# remotePath, because the derived CDN path is upstream-specific.
$scan = @()
$defsRoot = (Resolve-Path -LiteralPath $DefinitionsDir).Path
foreach ($f in (Get-ChildItem -LiteralPath $defsRoot -Recurse -File -Filter "*.master.definition.json" | Sort-Object FullName)) {
    $scan += [pscustomobject]@{ File = $f; Root = $defsRoot; Local = $false }
}
if ($LocalDefinitionsDir -and (Test-Path -LiteralPath $LocalDefinitionsDir)) {
    $localRoot = (Resolve-Path -LiteralPath $LocalDefinitionsDir).Path
    foreach ($f in (Get-ChildItem -LiteralPath $localRoot -Recurse -File -Filter "*.master.definition.json" | Sort-Object FullName)) {
        $scan += [pscustomobject]@{ File = $f; Root = $localRoot; Local = $true }
    }
}

foreach ($item in $scan) {
    $f       = $item.File
    $root    = $item.Root
    $isLocal = $item.Local
    $rel = $f.FullName.Substring($root.Length).TrimStart("\","/")

    $raw = Get-Content -LiteralPath $f.FullName -Raw -ErrorAction Stop
    $j = $null
    try { $j = $raw | ConvertFrom-Json -ErrorAction Stop }
    catch {
        $skipped += [pscustomobject]@{ path = $rel; reason = "json parse: $($_.Exception.Message)" }
        continue
    }

    # Required fields. displayName falls back to name.
    $id    = [string]$j.id
    $name  = [string]$j.name
    $disp  = if ($j.PSObject.Properties.Match('displayName').Count) { [string]$j.displayName } else { $name }
    if ([string]::IsNullOrEmpty($disp)) { $disp = $name }
    $group = if ($j.PSObject.Properties.Match('group').Count) { [string]$j.group } else { "" }
    $auth  = if ($j.PSObject.Properties.Match('author').Count) { [string]$j.author } else { "" }
    $dark  = if ($j.PSObject.Properties.Match('dark').Count) { [bool]$j.dark } else { $true }
    $prod  = if ($j.PSObject.Properties.Match('product').Count) { [string]$j.product } else { "community" }
    $cid   = if ($j.PSObject.Properties.Match('characterId').Count) { [string]$j.characterId } else { "" }

    if (-not $id)    { $skipped += [pscustomobject]@{ path=$rel; reason="missing id" }; continue }
    if (-not $name)  { $skipped += [pscustomobject]@{ path=$rel; reason="missing name" }; continue }

    # Upstream wins on an id collision; scan order guarantees upstream is
    # seen first, so this only ever drops repo-local duplicates.
    if ($seenIds.ContainsKey($id)) {
        $deduped += [pscustomobject]@{ path = $rel; id = $id }
        continue
    }
    $seenIds[$id] = $true

    # stickers.default is required (every upstream entry has it; we
    # still validate rather than assume).
    $stickerName  = $null
    $stickerAnch  = "right"
    $stickerOpa   = $null
    $secondaryObj = $null
    if ($j.PSObject.Properties.Match('stickers').Count -and $j.stickers) {
        $st = $j.stickers
        if ($st.PSObject.Properties.Match('default').Count -and $st.default) {
            $d = $st.default
            if ($d.PSObject.Properties.Match('name').Count)   { $stickerName = [string]$d.name }
            if ($d.PSObject.Properties.Match('anchor').Count) { $stickerAnch = [string]$d.anchor }
            if ($d.PSObject.Properties.Match('opacity').Count){ $stickerOpa  = $d.opacity }
        }
        if ($st.PSObject.Properties.Match('secondary').Count -and $st.secondary) {
            $secondaryObj = $st.secondary
        }
    }
    # Local artwork must carry an explicit remotePath; the derived CDN path
    # only exists for upstream definitions. A local definition may also ship
    # without artwork at all (pure palette theme).
    $stickerRemote = $null
    $bgRemote      = $null
    $bgName        = $null
    if ($isLocal) {
        if ($stickerName -and $j.stickers.default.PSObject.Properties.Match('remotePath').Count) {
            $stickerRemote = [string]$j.stickers.default.remotePath
        }
        if ($j.PSObject.Properties.Match('background').Count -and $j.background) {
            if ($j.background.PSObject.Properties.Match('remotePath').Count) {
                $bgRemote = [string]$j.background.remotePath
            }
            if ($j.background.PSObject.Properties.Match('name').Count) {
                $bgName = [string]$j.background.name
            }
        }
        if ($stickerName -and -not $stickerRemote) {
            Write-Warning "  local '$rel': stickers.default.name without remotePath; emitting without sticker"
            $stickerName = $null
        }
    }
    if (-not $stickerName -and -not $isLocal) {
        $skipped += [pscustomobject]@{ path=$rel; reason="missing stickers.default.name" }
        continue
    }
    $hasSticker = [bool]$stickerName
    $hasBg      = [bool]$bgRemote -or $hasSticker
    if (-not $bgName) { $bgName = $stickerName }
    if (-not $bgName) { $bgName = "background.png" }

    # baseBackground is the only color the runtime strictly needs (see
    # load_definition in src/doki/theme.cpp). Surface other colors for
    # future IDA surfaces but keep the parser contract simple.
    if (-not $j.PSObject.Properties.Match('colors').Count -or -not $j.colors.baseBackground) {
        $skipped += [pscustomobject]@{ path=$rel; reason="missing colors.baseBackground" }
        continue
    }

    # Build a deterministic colors object (sorted keys, normalized hex
    # to lowercase). Values that are not strings are dropped.
    $colorsOut = [ordered]@{}
    foreach ($k in ($j.colors.PSObject.Properties | Sort-Object Name)) {
        $v = $k.Value
        if ($v -is [string]) {
            $vs = [string]$v
            if ($vs.Length -gt 0 -and $vs[0] -eq '#') { $vs = $vs.ToLower() }
            $colorsOut[$k.Name] = $vs
        }
    }
    $colorsTable = [ordered]@{}
    foreach ($k in $colorsOut.Keys) { $colorsTable[$k] = $colorsOut[$k] }
    $colorsObj = [pscustomobject]$colorsTable

    # Overrides.editorScheme.colors: same treatment.
    $overridesObj = $null
    $hasOverrides = $j.PSObject.Properties.Match('overrides').Count -and $j.overrides
    $hasEdScheme  = $hasOverrides -and $j.overrides.PSObject.Properties.Match('editorScheme').Count -and $j.overrides.editorScheme
    $hasEdColors  = $hasEdScheme -and $j.overrides.editorScheme.PSObject.Properties.Match('colors').Count -and $j.overrides.editorScheme.colors
    if ($hasEdColors) {
        $os = [ordered]@{}
        foreach ($k in ($j.overrides.editorScheme.colors.PSObject.Properties | Sort-Object Name)) {
            $v = $k.Value
            if ($v -is [string]) {
                $vs = [string]$v
                if ($vs.Length -gt 0 -and $vs[0] -eq '#') { $vs = $vs.ToLower() }
                $os[$k.Name] = $vs
            }
        }
        $ostable = [ordered]@{}
        foreach ($k in $os.Keys) { $ostable[$k] = $os[$k] }
        $overridesObj = [pscustomobject]@{ editorScheme = [pscustomobject]@{ colors = [pscustomobject]$ostable } }
    }

    # Raw CSS overrides. The definition may use either shape:
    #   [{selector, property, value}, ...]           (preferred: arbitrary
    #   { "<selector>": { "<prop>": "<value>" } }     selectors as data)
    # The catalog always emits the array shape, because Windows PowerShell's
    # ConvertFrom-Json cannot build members whose name is a CSS selector.
    $idaOverridesObj = $null
    if ($j.PSObject.Properties.Match('idaOverrides').Count -and $j.idaOverrides) {
        $list = @()
        $raw = $j.idaOverrides
        if ($raw -is [System.Collections.IEnumerable] -and -not ($raw -is [string])) {
            foreach ($e in $raw) {
                if (-not $e) { continue }
                if ($e.PSObject.Properties.Match('selector').Count) {
                    $sel  = [string]$e.selector
                    $prop = [string]$e.property
                    $val  = [string]$e.value
                    if ($sel -and $prop -and $val) {
                        $list += [pscustomobject]([ordered]@{ selector = $sel; property = $prop; value = $val })
                    }
                }
            }
        } else {
            foreach ($sel in ($raw.PSObject.Properties | Sort-Object Name)) {
                if (-not $sel.Value) { continue }
                foreach ($p in ($sel.Value.PSObject.Properties | Sort-Object Name)) {
                    if ($p.Value -is [string]) {
                        $list += [pscustomobject]([ordered]@{ selector = [string]$sel.Name; property = $p.Name; value = [string]$p.Value })
                    }
                }
            }
        }
        if ($list.Count -gt 0) { $idaOverridesObj = $list }
    }

    # Stickers object: default + optional secondary. Emitted only when the
    # theme actually carries artwork (see the local-artwork rules above).
    # NOTE: the IDA overlay pins the sticker to the bottom-right corner of the
    # active view regardless of what the upstream definition says (the
    # upstream JSON still carries per-character anchors from its CSS-only
    # days, e.g. "center" for Echidna). We normalize every emitted sticker
    # anchor to "bottom" so the catalog is self-consistent with that policy;
    # the runtime also enforces it as a safety net (see kOverlayStickerAnchor
    # in src/doki/apply.cpp).
    $stickersObj = $null
    $bgObj       = $null
    if ($hasSticker) {
        if (-not $stickerRemote) { $stickerRemote = Get-StickerPath -RelJsonPath $rel -StickerName $stickerName }
        $stickerTbl = [ordered]@{}
        $defaultTbl = [ordered]@{
            name        = $stickerName
            anchor      = "bottom"
            remotePath  = $stickerRemote
        }
        if ($null -ne $stickerOpa) { $defaultTbl["opacity"] = $stickerOpa }
        $stickerTbl["default"] = [pscustomobject]$defaultTbl

        if ($secondaryObj) {
            $secName = $null
            $secAnch = $null
            $secOpa  = $null
            if ($secondaryObj.PSObject.Properties.Match('name').Count)    { $secName = [string]$secondaryObj.name }
            if ($secondaryObj.PSObject.Properties.Match('anchor').Count)  { $secAnch = [string]$secondaryObj.anchor }
            if ($secondaryObj.PSObject.Properties.Match('opacity').Count) { $secOpa  = $secondaryObj.opacity }
            if ($secName) {
                $secRemote = $null
                if ($isLocal) {
                    if ($secondaryObj.PSObject.Properties.Match('remotePath').Count) {
                        $secRemote = [string]$secondaryObj.remotePath
                    }
                } else {
                    $secRemote = Get-StickerPath -RelJsonPath $rel -StickerName $secName
                }
                if ($secRemote) {
                    $secTbl = [ordered]@{
                        name        = $secName
                        anchor      = "bottom"
                        remotePath  = $secRemote
                    }
                    if ($null -ne $secOpa) { $secTbl["opacity"] = $secOpa }
                    $stickerTbl["secondary"] = [pscustomobject]$secTbl
                }
            }
        }
        $stickersObj = [pscustomobject]$stickerTbl
    }

    if ($hasBg) {
        if (-not $bgRemote) { $bgRemote = "backgrounds/wallpapers/transparent/$stickerName" }
        $bgObj = [pscustomobject]([ordered]@{
            name        = $bgName
            anchor      = "center"
            remotePath  = $bgRemote
        })
    }

    $entryTbl = [ordered]@{
        id           = $id
        characterId  = $cid
        name         = $name
        displayName  = $disp
        group        = $group
        author       = $auth
        dark         = $dark
        product      = $prod
        colors       = $colorsObj
        overrides    = $overridesObj
    }
    if ($stickersObj) { $entryTbl["stickers"]   = $stickersObj }
    if ($bgObj)       { $entryTbl["background"] = $bgObj }
    if ($idaOverridesObj) { $entryTbl["idaOverrides"] = $idaOverridesObj }
    $entryTbl["sourcePath"] = "definitions/$($rel -replace '\\','/')"
    $entries += ,([pscustomobject]$entryTbl)
}

# Sort deterministically.
$sorted = @($entries | Sort-Object -Property `
    @{Expression={$_.group}; Ascending=$true},
    @{Expression={$_.displayName}; Ascending=$true},
    @{Expression={$_.name}; Ascending=$true},
    @{Expression={$_.id}; Ascending=$true})

# Source / provenance block.
$sourceTbl = [ordered]@{
    schemaVersion = 1
    generator     = "tools/generate_theme_catalog.ps1"
}
if ($UpstreamRef) { $sourceTbl["upstreamRef"] = $UpstreamRef }
if ($IncludeTimestamps) {
    $sourceTbl["generatedAt"] = (Get-Date).ToUniversalTime().ToString("o")
}

$catalog = [pscustomobject]([ordered]@{
    source  = [pscustomobject]$sourceTbl
    themes  = $sorted
})

# Emitted metadata (skipped themes) is reported via stderr / console.
# The catalog itself contains only the usable themes.
$outDir = Split-Path -Parent $OutputPath
if (-not (Test-Path $outDir)) { New-Item -ItemType Directory -Force $outDir | Out-Null }
# Use a 2-space indent for stable, human-readable diffs.
$json = $catalog | ConvertTo-Json -Depth 16
Set-Content -LiteralPath $OutputPath -Value $json -Encoding utf8

Write-Output "catalog -> $OutputPath"
Write-Output ("  themes : {0}" -f $sorted.Count)
Write-Output ("  skipped: {0}" -f $skipped.Count)
Write-Output ("  deduped: {0}" -f $deduped.Count)
foreach ($d in $deduped) {
    Write-Output ("  local '{0}' dropped: id {1} already in catalog" -f $d.path, $d.id)
}
foreach ($s in $skipped) {
    Write-Warning ("  skip '{0}': {1}" -f $s.path, $s.reason)
}
if ($skipped.Count -gt 0) { exit 1 }
