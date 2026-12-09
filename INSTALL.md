# Installing Doki Theme for IDA

## Requirements
- IDA Pro 9.2 - 9.5 (Windows, x64).
- Internet access on the first apply of each theme (subsequent applies
  work offline from the local cache).

## Install

**From the Hex-Rays Plugin Manager (recommended)**
```console
hcli plugin install doki-theme
```
`hcli` is the [Hex-Rays CLI](https://hcli.docs.hex-rays.com/). The plugin
is installed into `$IDAUSR\plugins\doki-theme\`, and IDA loads it on the
next start.

**From the release ZIP**
Each release carries one archive per supported IDA version,
`doki-theme-ida<version>-<plugin version>.zip` (for example
`doki-theme-ida9.4-1.0.0.zip`). Pick the one matching your IDA version,
unpack it and copy the `doki-theme` folder into your IDA `plugins`
directory, either:
   - the IDA install dir: `<IDADIR>\plugins\`, or
   - your user dir: `%APPDATA%\Hex-Rays\IDA Pro\plugins\` (`$IDAUSR`).

The folder must keep `ida-plugin.json` next to `doki_theme.dll`; that
manifest is what tells IDA and the plugin manager which file to load.

   > The archive is tied to one IDA version: it is built against that
   > version's SDK and its manifest pins `plugin.idaVersions` to it, so
   > the plugin manager cannot hand it to a different IDA release.

The theme catalog is embedded in the DLL, so there is no separate
`theme_catalog.json` to install. Sticker and wallpaper images are NOT
shipped in the package; the plugin downloads them on first use.

## First-use asset download
The first time you apply a character, the plugin downloads its sticker
and full-listing wallpaper from
`https://doki.assets.unthrottled.io` and caches them under:
```
%APPDATA%\Hex-Rays\IDA Pro\doki-theme\cache\stickers\
%APPDATA%\Hex-Rays\IDA Pro\doki-theme\cache\wallpapers\
```
- Downloads are silent and bounded (15s timeout). If a fetch fails for
  any reason (offline, HTTP error, invalid file), the colors and nav
  band still apply; only the missing artwork is skipped.
- Cached assets are used offline on subsequent applies; no further network
  access is required.
- Failures log a concise warning to IDA's output window and are retried
  the next time the same theme is applied.

## Use
Open the **Options** menu:
- **Doki Theme: Pick character...** — choose a character from the list.
- **Doki Theme: Random character** / **Next character** — cycle quickly.
- **Doki Theme: Toggle sticker** — show/hide the character artwork.
- **Doki Theme: Toggle wallpaper** — show/hide the full-listing wallpaper.
- **Doki Theme: Restore default** — go back to your previous IDA theme.

Selecting a character:
- downloads the artwork on first use (cached for the next time),
- updates the **navigation band** colors immediately, and
- writes an IDA theme under `%APPDATA%\Hex-Rays\IDA Pro\themes\doki-<name>\`
  and activates it. The full **UI chrome + disassembly listing** colors
  apply after you **restart IDA** (or reselect the theme in
  *Options ▸ Colors*), because IDA loads theme CSS at startup.

Your selected character, sticker and wallpaper preferences persist
across restarts (`%APPDATA%\Hex-Rays\IDA Pro\doki-theme\config.json`).

## Uninstall
Installed through the plugin manager:
```console
hcli plugin uninstall doki-theme
```
Installed from a ZIP: remove the `doki-theme` folder from the IDA
`plugins` directory, the `doki-theme\` folder under `$IDAUSR`, and any
`themes\doki-*` folders. Use *Options ▸ Colors* (or **Restore default**)
to pick a non-doki theme.
