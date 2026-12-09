//----------------------------------------------------------------------------
// Doki Theme - self-tests.
//
// Headless: runs in non-GUI mode against the deployed catalog
// (generated/theme_catalog.json -> $IDAUSR/doki-theme/theme_catalog.json)
// when available, and otherwise against the bundled definitions/
// directory. The tests assert catalog-level invariants rather than
// hard-coding specific theme names.
//----------------------------------------------------------------------------
// nlohmann/json must come BEFORE any IDA SDK header so the SDK's
// pro.h #defines of snprintf->dont_use_snprintf don't break json.hpp.
// Our own doki/log.h pulls pro.h in, so json is included first.
#include <nlohmann/json.hpp>

    // 4. Sticker remote path is well-formed and unique-per-theme.
    CHECK(t.sticker.valid(),            "%s: sticker declared\n", t.displayName.c_str());
    CHECK(!t.sticker.remote_path.empty(),
          "%s: sticker remote_path populated ('%s')\n",
          t.displayName.c_str(), t.sticker.remote_path.c_str());
    CHECK(t.sticker.remote_path.rfind("stickers/vscode/", 0) == 0,
          "%s: sticker remote_path starts with stickers/vscode/ ('%s')\n",
          t.displayName.c_str(), t.sticker.remote_path.c_str());
    bool stk_new = seen_sticker_paths.insert(t.sticker.remote_path).second;
    CHECK(stk_new, "sticker remote_path '%s' is unique\n",
          t.sticker.remote_path.c_str());
    CHECK(t.background.valid(),         "%s: background declared\n", t.displayName.c_str());
    CHECK(!t.background.remote_path.empty(),
          "%s: background remote_path populated ('%s')\n",
          t.displayName.c_str(), t.background.remote_path.c_str());
    CHECK(t.background.remote_path.rfind("backgrounds/wallpapers/transparent/", 0) == 0,
          "%s: background remote_path uses transparent variant ('%s')\n",
          t.displayName.c_str(), t.background.remote_path.c_str());
    bool wall_new = seen_wallpaper_paths.insert(t.background.remote_path).second;
    CHECK(wall_new, "background remote_path '%s' is unique\n",
          t.background.remote_path.c_str());
           && css.find("doki-css-revision: 2") != std::string::npos
#if DOKI_HAS_EMBEDDED_CATALOG
// Same runtime source of truth as plugin.cpp. Without this the self-test
// looks only at $IDAUSR/doki-theme/theme_catalog.json, which is no longer
// deployed now that the catalog is embedded in the DLL.
#include "theme_catalog_embed.hpp"
#endif

#include "doki/selftest.h"
#include "doki/assets.h"
#include "doki/color.h"
#include "doki/ctext.h"
#include "doki/palette.h"
#include "doki/css.h"
#include "doki/registry.h"
#include "doki/paths.h"
#include "doki/log.h"
#include "doki/config.h"

#include <lines.hpp>   // COLOR_ON / COLOR_OFF / COLOR_*

#include <sstream>

#include <string>
#include <set>

namespace doki
{

static int g_failures = 0;

#define CHECK(cond, ...)                              \
  do {                                                \
    if ( cond ) {                                     \
      doki::msg_log("  PASS: " __VA_ARGS__);          \
    } else {                                          \
      ++g_failures;                                   \
      doki::msg_log("  FAIL: " __VA_ARGS__);          \
    }                                                 \
  } while ( 0 )

static bool color_conversion_tests()
{
  doki::msg_log("color conversion:\n");

  Rgba c;
  // Canonical case from the plan: #3C82F6 -> 0x00F6823C (red is LSB).
  bool ok = parse_hex_color("#3C82F6", &c);
  CHECK(ok && c.r == 0x3C && c.g == 0x82 && c.b == 0xF6,
        "parse #3C82F6 -> r=%02x g=%02x b=%02x\n", c.r, c.g, c.b);
  CHECK(to_bgr24(c) == 0x00F6823Cu,
        "to_bgr24(#3C82F6) = 0x%06X (expect 0x00F6823C)\n", to_bgr24(c));

  // Short form #fff -> white.
  Rgba w;
  CHECK(parse_hex_color("#fff", &w) && w.r == 0xFF && w.g == 0xFF && w.b == 0xFF,
        "parse #fff -> #%02x%02x%02x\n", w.r, w.g, w.b);

  // Alpha form.
  Rgba a;
  CHECK(parse_hex_color("#11223380", &a) && a.a == 0x80,
        "parse #11223380 alpha = 0x%02x (expect 0x80)\n", a.a);

  // bg-with-alpha must never have a zero alpha byte.
  Rgba opaque{0x10, 0x20, 0x30, 0xFF};
  CHECK((to_bg_with_alpha(opaque) >> 24) == 0xFFu,
        "to_bg_with_alpha alpha byte = 0x%02X\n", to_bg_with_alpha(opaque) >> 24);

  // Round trip via CSS hex.
  CHECK(to_css_hex(c) == "#3c82f6", "to_css_hex -> %s\n", to_css_hex(c).c_str());

  CHECK(contrast_ratio(Rgba{0,0,0,255}, Rgba{255,255,255,255}) > 20.9,
        "black/white contrast ratio = %.2f\n",
        contrast_ratio(Rgba{0,0,0,255}, Rgba{255,255,255,255}));
  Rgba adjusted = ensure_contrast(Rgba{0x22,0x22,0x22,255}, Rgba{0x20,0x20,0x20,255}, 3.0,
                                  ContrastPreference::Lighten);
  CHECK(contrast_ratio(adjusted, Rgba{0x20,0x20,0x20,255}) >= 3.0,
        "ensure_contrast raises dark-on-dark ratio to %.2f\n",
        contrast_ratio(adjusted, Rgba{0x20,0x20,0x20,255}));

  // Reject garbage.
  Rgba junk;
  CHECK(!parse_hex_color("not-a-color", &junk), "reject 'not-a-color'\n");

  return g_failures == 0;
}

// Load the same catalog the runtime uses: the embedded blob when available,
// the on-disk copy otherwise. Returns the number of loaded themes.
static size_t load_catalog_for_tests(ThemeRegistry &reg)
{
#if DOKI_HAS_EMBEDDED_CATALOG
  size_t loaded = reg.load_catalog_from_memory(
      reinterpret_cast<const char *>(doki::theme_catalog_json),
      doki::theme_catalog_json_len,
      "embedded theme_catalog.json");
  if ( loaded != 0 )
    return loaded;
#endif
  return reg.load_catalog(catalog_path());
}

static void load_registry_with_fallback(ThemeRegistry &reg)
{
  // Prefer the deployed catalog; fall back to the legacy
  // definitions/ directory when the catalog is missing (e.g. local
  // development without an explicit deploy).
  if ( load_catalog_for_tests(reg) == 0 )
  {
    doki::msg_log("  catalog not deployed, falling back to %s\n",
                  definitions_dir().c_str());
    reg.load_dir(definitions_dir());
  }
}

static void palette_completeness_test()
{
  doki::msg_log("palette completeness:\n");

  ThemeRegistry reg;
  load_registry_with_fallback(reg);
  if ( reg.empty() )
  {
    ++g_failures;
    doki::msg_log("  FAIL: no themes available to map\n");
    return;
  }

  for ( const auto &t : reg.themes() )
  {
    IdaPalette p = map_theme(t);

    // Phase 1: ui_accent / editor_accent / accent split.
    //   - p.accent must always equal p.ui_accent.
    //   - If the definition exposes chrome_accent_color (pre-merge base
    //     accent captured by theme.cpp), p.ui_accent must equal that.
    //   - Else p.ui_accent must equal the merged accentColor.
    //   - If the definition exposes editor_accent_color, p.editor_accent
    //     must equal that; else it must fall back to p.ui_accent.
    CHECK(p.accent == p.ui_accent,
          "  accent aliases ui_accent for %s\n", t.displayName.c_str());

    doki::msg_log("  %s [%s]: bg=%s text=%s accent=%s kw=%s str=%s nav=%s..%s\n",
                  t.displayName.c_str(), p.dark ? "dark" : "light",
                  to_css_hex(p.base_bg).c_str(),
                  to_css_hex(p.text).c_str(),
                  to_css_hex(p.accent).c_str(),
                  to_css_hex(p.lst_keyword).c_str(),
                  to_css_hex(p.lst_string).c_str(),
                  to_css_hex(p.nav_start).c_str(),
                  to_css_hex(p.nav_stop).c_str());

    if ( !t.chrome_accent_color.empty() )
    {
      Rgba cacc;
      bool cacc_ok = parse_hex_color(t.chrome_accent_color, &cacc)
                  && cacc == p.ui_accent;
      CHECK(cacc_ok,
            "  ui_accent=%s matches captured chrome_accent for %s (expected %s)\n",
            to_css_hex(p.ui_accent).c_str(),
            t.displayName.c_str(),
            t.chrome_accent_color.c_str());
    }
    else if ( t.has_color("accentColor") )
    {
      Rgba acc;
      bool acc_ok = parse_hex_color(t.color("accentColor"), &acc)
                 && acc == p.ui_accent;
      CHECK(acc_ok,
            "  ui_accent=%s matches merged accentColor for %s (expected %s)\n",
            to_css_hex(p.ui_accent).c_str(),
            t.displayName.c_str(),
            t.color("accentColor").c_str());
    }

    if ( !t.editor_accent_color.empty() )
    {
      Rgba eacc;
      bool eacc_ok = parse_hex_color(t.editor_accent_color, &eacc)
                  && eacc == p.editor_accent;
      CHECK(eacc_ok,
            "  editor_accent=%s matches captured override for %s (expected %s)\n",
            to_css_hex(p.editor_accent).c_str(),
            t.displayName.c_str(),
            t.editor_accent_color.c_str());
    }
    else
    {
      CHECK(p.editor_accent == p.ui_accent,
            "  editor_accent falls back to ui_accent when no override (%s)\n",
            t.displayName.c_str());
    }

CHECK(contrast_ratio(p.lst_text, p.lst_bg) >= 3.8
          && contrast_ratio(p.lst_keyword, p.lst_bg) >= 2.8
          && contrast_ratio(p.lst_string, p.lst_bg) >= 2.8
          && contrast_ratio(p.lst_comment, p.lst_bg) >= 2.4,
          "  core listing contrast sane for %s (text %.2f kw %.2f str %.2f comment %.2f)\n",
          t.displayName.c_str(),
          contrast_ratio(p.lst_text, p.lst_bg),
          contrast_ratio(p.lst_keyword, p.lst_bg),
          contrast_ratio(p.lst_string, p.lst_bg),
          contrast_ratio(p.lst_comment, p.lst_bg));

    // Broad chrome roles (Phase 11): window/chrome/surface text legibility.
    // These are bound to text in the generated CSS via the broad Qt block,
    // so they should pass a loose 2.4 floor (not strict body-text).
    CHECK(contrast_ratio(p.text, p.window_bg) >= 2.4
          && contrast_ratio(p.text, p.chrome_header) >= 2.4
          && contrast_ratio(p.text, p.surface_alt) >= 2.4
          && contrast_ratio(p.text, p.surface_raised) >= 2.4,
          "  broad chrome contrast sane for %s (win %.2f hdr %.2f surf %.2f surfHi %.2f)\n",
          t.displayName.c_str(),
          contrast_ratio(p.text, p.window_bg),
          contrast_ratio(p.text, p.chrome_header),
          contrast_ratio(p.text, p.surface_alt),
          contrast_ratio(p.text, p.surface_raised));

    if ( t.has_color("errorColor") )
    {
      Rgba err;
      CHECK(parse_hex_color(t.color("errorColor"), &err)
            && contrast_ratio(p.error, p.base_bg) >= 2.8,
            "  errorColor maps to readable error role for %s (%s -> %s)\n",
            t.displayName.c_str(), t.color("errorColor").c_str(),
            to_css_hex(p.error).c_str());
    }

    if ( t.has_color("diff.inserted") || t.has_color("diff.deleted") || t.has_color("diff.modified") )
    {
      CHECK(p.diff_inserted.a != 0 && p.diff_deleted.a != 0 && p.diff_modified.a != 0,
            "  diff colors map to non-transparent overlay roles for %s\n",
            t.displayName.c_str());
    }
  }
}

// Look up a definition's catalog value and parse it. Logs and returns
// false if the key is missing or malformed, so callers can skip the
// comparison instead of using an uninitialized Rgba.
static bool parse_expected_color(const DokiThemeDefinition &def,
                                 const char *key,
                                 Rgba *out)
{
  if ( !def.has_color(key) )
  {
    doki::msg_log("    missing expected color %s\n", key);
    return false;
  }
  if ( !parse_hex_color(def.color(key), out) )
  {
    doki::msg_log("    invalid expected color %s='%s'\n",
                  key, def.color(key).c_str());
    return false;
  }
  return true;
}

// Spot-check Echidna: confirms the editor-accent split, selection alpha,
// and the new chrome/breakpoint roles map to the expected catalog values.
static void echidna_specific_test()
{
  doki::msg_log("echidna invariants:\n");

  ThemeRegistry reg;
  if ( load_catalog_for_tests(reg) == 0 )
  {
    doki::msg_log("  (catalog not deployed; skipping Echidna spot-check)\n");
    return;
  }

  const DokiThemeDefinition *echidna = nullptr;
  for ( const auto &t : reg.themes() )
  {
    if ( t.name == "Echidna" ) { echidna = &t; break; }
  }
  if ( echidna == nullptr )
  {
    ++g_failures;
    doki::msg_log("  FAIL: Echidna definition not found in catalog\n");
    return;
  }

  IdaPalette p = map_theme(*echidna);

  // Phase 1 split: chrome accent is the base near-white #ececec, while
  // the listing/decompiler accent is the editorScheme override #7ceec8.
  Rgba mint;       parse_hex_color("#7ceec8", &mint);
  Rgba near_white; parse_hex_color("#ececec", &near_white);
  CHECK(p.ui_accent == near_white,
        "  Echidna ui_accent=%s (expected #ececec)\n",
        to_css_hex(p.ui_accent).c_str());
  CHECK(p.accent == p.ui_accent,
        "  Echidna accent aliases ui_accent\n");
  CHECK(p.editor_accent == mint,
        "  Echidna editor_accent=%s (expected #7ceec8)\n",
        to_css_hex(p.editor_accent).c_str());
  CHECK(echidna->chrome_accent_color == "#ececec",
        "  Echidna chrome_accent_color='%s' (expected #ececec)\n",
        echidna->chrome_accent_color.c_str());
  CHECK(echidna->editor_accent_color == "#7ceec8",
        "  Echidna editor_accent_color='%s' (expected #7ceec8)\n",
        echidna->editor_accent_color.c_str());

  // selectionBackgroundTransparent = #274540aa -> alpha byte 0xAA survives.
  Rgba sel_alpha; parse_hex_color("#274540aa", &sel_alpha);
  CHECK(p.selection_bg_alpha == sel_alpha && p.selection_bg_alpha.a == 0xAA,
        "  Echidna selection_bg_alpha=%s a=%u (expected #274540aa a=170)\n",
        to_css_rgba(p.selection_bg_alpha).c_str(),
        (uint)p.selection_bg_alpha.a);

  // Chrome roles pulled from catalog values.
  Rgba hdr;
  CHECK(parse_expected_color(*echidna, "headerColor", &hdr)
        && p.chrome_header == hdr,
        "  Echidna chrome_header=%s (expected %s)\n",
        to_css_hex(p.chrome_header).c_str(),
        echidna->color("headerColor").c_str());
  Rgba contrast;
  CHECK(parse_expected_color(*echidna, "contrastColor", &contrast)
        && p.chrome_contrast == contrast,
        "  Echidna chrome_contrast=%s (expected %s)\n",
        to_css_hex(p.chrome_contrast).c_str(),
        echidna->color("contrastColor").c_str());

  // Breakpoint colors.
  Rgba bpa;
  CHECK(parse_expected_color(*echidna, "breakpointActiveColor", &bpa)
        && p.bp_active == bpa,
        "  Echidna bp_active=%s (expected %s)\n",
        to_css_hex(p.bp_active).c_str(),
        echidna->color("breakpointActiveColor").c_str());
  Rgba bpi;
  CHECK(parse_expected_color(*echidna, "breakpointColor", &bpi)
        && p.bp_inactive == bpi,
        "  Echidna bp_inactive=%s (expected %s)\n",
        to_css_hex(p.bp_inactive).c_str(),
        echidna->color("breakpointColor").c_str());

  // Search roles.
  Rgba sbg;
  CHECK(parse_expected_color(*echidna, "searchBackground", &sbg)
        && p.search_bg == sbg,
        "  Echidna search_bg=%s (expected %s)\n",
        to_css_hex(p.search_bg).c_str(),
        echidna->color("searchBackground").c_str());

  // Accent transparency utilities.
  Rgba a35;
  CHECK(parse_expected_color(*echidna, "accentColorTransparent", &a35)
        && p.accent_a35 == a35 && p.accent_a35.a == 0x5A,
        "  Echidna accent_a35=%s a=%u (expected alpha=0x5A)\n",
        to_css_rgba(p.accent_a35).c_str(),
        (uint)p.accent_a35.a);

  // lst_info / lst_unused pull from infoForeground / unusedColor.
  Rgba info;
  CHECK(parse_expected_color(*echidna, "infoForeground", &info)
        && p.lst_info == info,
        "  Echidna lst_info=%s (expected %s)\n",
        to_css_hex(p.lst_info).c_str(),
        echidna->color("infoForeground").c_str());
  Rgba unused;
  CHECK(parse_expected_color(*echidna, "unusedColor", &unused)
        && p.lst_unused == unused,
        "  Echidna lst_unused=%s (expected %s)\n",
        to_css_hex(p.lst_unused).c_str(),
        echidna->color("unusedColor").c_str());
}

// Verify every "${name}" reference in css has a matching "@def name ".
static bool refs_resolved(const std::string &css)
{
  size_t pos = 0;
  while ( (pos = css.find("${", pos)) != std::string::npos )
  {
    size_t end = css.find('}', pos);
    if ( end == std::string::npos )
      return false;
    std::string name = css.substr(pos + 2, end - (pos + 2));
    if ( css.find("@def " + name + " ") == std::string::npos )
    {
      doki::msg_log("    unresolved ${%s}\n", name.c_str());
      return false;
    }
    pos = end + 1;
  }
  return true;
}

// Spot-check the bundled JetBrains Monokai Pro light themes: both ship
// without artwork, pin the decompiler punctuation/operator split, and carry
// the four overrides that keep the Hex-Rays name / punctuation roles on the
// JetBrains token colors.
static void monokai_check_theme(const char *name)
{
  ThemeRegistry reg;
  if ( load_catalog_for_tests(reg) == 0 )
  {
    doki::msg_log("  (catalog not deployed; skipping Monokai spot-check)\n");
    return;
  }

  const DokiThemeDefinition *mk = nullptr;
  for ( const auto &t : reg.themes() )
  {
    if ( t.name == name ) { mk = &t; break; }
  }
  if ( mk == nullptr )
  {
    ++g_failures;
    doki::msg_log("  FAIL: %s definition not found in catalog\n", name);
    return;
  }

  CHECK(!mk->dark, "  %s is a light theme\n", name);
  CHECK(!mk->sticker.valid() && !mk->background.valid(),
        "  %s ships without sticker / wallpaper\n", name);

  const IdaPalette p = map_theme(*mk);

  // Every pinned role must honor the definition key. Colors that sit below
  // the 3:1 readability floor (punctuationColor #92898a is right on it) are
  // darkened by readable(), so those are checked against the floor instead
  // of the literal value.
  auto expect_role = [&](const char *key, const Rgba &role)
  {
    Rgba want;
    if ( !parse_expected_color(*mk, key, &want) )
    {
      ++g_failures;
      return;
    }
    if ( contrast_ratio(want, p.lst_bg) >= 3.0 )
    {
      CHECK(role == want, "  Monokai %s=%s (expected %s)\n", key,
            to_css_hex(role).c_str(), mk->color(key).c_str());
    }
    else
    {
      CHECK(contrast_ratio(role, p.lst_bg) >= 3.0
            && relative_luminance(role) < relative_luminance(want),
            "  Monokai %s=%s (definition %s below 3:1; darkened to floor)\n",
            key, to_css_hex(role).c_str(), mk->color(key).c_str());
    }
  };

  expect_role("punctuationColor",   p.lst_punctuation);
  expect_role("operatorColor",      p.lst_operator);
  expect_role("instructionColor",   p.lst_instruction);
  expect_role("functionNameColor",  p.lst_function);
  expect_role("preprocessorColor",  p.lst_preprocessor);
  expect_role("keyword2Color",      p.lst_keyword2);
  expect_role("keyword3Color",      p.lst_keyword3);

  // The themes pin the user's reference theme (themes/Monokai Light/theme.css)
  // property-for-property, plus the dialog foregrounds IDA's palette would
  // otherwise paint; the pins must survive CSS generation and land after the
  // generated blocks.
  size_t props = 0;
  for ( const auto &sel : mk->ida_overrides )
    props += sel.second.size();
  CHECK(props >= 200, "  %s pins %u idaOverride properties\n", name,
        (uint)props);
  const std::string css = generate_theme_css(*mk, p, CssOptions{});
  const size_t block = css.find("definition overrides (idaOverrides)");
  CHECK(block != std::string::npos,
        "  %s CSS carries the override block\n", name);
  if ( block == std::string::npos )
    return;

  const std::string pinned[] = {
      "qproperty-line-fg-insn: ",
      "qproperty-line-fg-regular-data-name: ",
      "qproperty-line-fg-alt-opnd: ",
      // The decompiler keeps IDA's base defaults (the look of the user's
      // reference theme) instead of doki's role model.
      "qproperty-function-name-color: blue",
      "qproperty-numeric-constant-color: green",
      "qproperty-symbol-color: navy",
  };
  for ( const std::string &want : pinned )
  {
    CHECK(css.find(want, block) != std::string::npos,
          "  %s CSS pins %s in the trailing override block\n", name,
          want.c_str());
  }

  // Dialog widgets fall back to IDA's palette (light blue labels, magenta
  // button text) unless the theme pins their foreground.
  for ( const char *sel : { "QRadioButton", "QCheckBox", "QPushButton", "QLabel" } )
  {
    const auto it = mk->ida_overrides.find(sel);
    CHECK(it != mk->ida_overrides.end()
            && it->second.count("color") == 1
            && it->second.at("color") == mk->color("foregroundColor"),
          "  %s pins the %s foreground to the theme foreground\n", name, sel);
  }

  // IDA drops a widget-property rule whose selector list mixes the bare
  // widget selector with its os-dark-theme variant (decompiler view), so the
  // generated blocks and the overrides must emit the two forms separately.
  CHECK(css.find("text_area_t,\ntext_area_t[os-dark-theme=\"true\"]")
            == std::string::npos
        && css.find("syntax_color_t,\nsyntax_color_t[os-dark-theme=\"true\"]")
            == std::string::npos,
        "  %s emits no mixed bare/variant selector lists\n", name);
  CHECK(css.find("text_area_t\n{") != std::string::npos
        && css.find("syntax_color_t\n{") != std::string::npos,
        "  %s emits single-selector decompiler blocks\n", name);
  CHECK(css.find("syntax_color_t[os-dark-theme=\"true\"]\n{", block)
            != std::string::npos,
        "  %s overrides are mirrored for os-dark-theme\n", name);
}

// Both JetBrains light variants must be present and satisfy the invariants.
static void monokai_specific_test()
{
  doki::msg_log("monokai invariants:\n");

  static const char *const names[] = {
      "Monokai Pro Light", "Monokai Pro Light (Filter Sun)" };
  for ( const char *name : names )
    monokai_check_theme(name);
}

// Config round-trip + liveNavColorizerEnabled default test. The plugin
// stores/loads config.json; the in-memory C++ code path is identical
// to disk I/O minus the file write. We verify that:
//   1. DokiConfig defaults to liveNavColorizerEnabled = false.
//   2. save_config serializes the key; load_config round-trips it.
//   3. Older configs without the key parse to false.
static void config_round_trip_test()
{
  doki::msg_log("config round-trip:\n");

  // 1. Defaults.
  doki::DokiConfig fresh;
  CHECK(fresh.live_nav_colorizer_enabled == false,
        "default liveNavColorizerEnabled is false (CSS navband wins)\n");

  // 2. Round-trip via JSON (mirror of config.cpp load/save).
  doki::DokiConfig cfg;
  cfg.selected_id = "reZero-rem";
  cfg.sticker_enabled = false;
  cfg.wallpaper_enabled = true;
  cfg.original_theme = "dark";
  cfg.live_nav_colorizer_enabled = true;

  nlohmann::json j;
  j["selectedId"] = cfg.selected_id;
  j["stickerEnabled"] = cfg.sticker_enabled;
  j["wallpaperEnabled"] = cfg.wallpaper_enabled;
  j["originalTheme"] = cfg.original_theme;
  j["liveNavColorizerEnabled"] = cfg.live_nav_colorizer_enabled;
  const std::string blob = j.dump(2);

  nlohmann::json jin;
  {
    std::istringstream iss(blob);
    iss >> jin;
  }
  doki::DokiConfig rt;
  rt.selected_id = jin.value("selectedId", std::string());
  rt.sticker_enabled = jin.value("stickerEnabled", true);
  rt.wallpaper_enabled = jin.value("wallpaperEnabled", true);
  rt.original_theme = jin.value("originalTheme", std::string());
  rt.live_nav_colorizer_enabled = jin.value("liveNavColorizerEnabled", false);

  CHECK(rt.selected_id == "reZero-rem", "selectedId round-trip\n");
  CHECK(rt.sticker_enabled == false, "stickerEnabled round-trip\n");
  CHECK(rt.wallpaper_enabled == true, "wallpaperEnabled round-trip\n");
  CHECK(rt.original_theme == "dark", "originalTheme round-trip\n");
  CHECK(rt.live_nav_colorizer_enabled == true,
        "liveNavColorizerEnabled=true round-trips\n");

  // 3. Older config without the key defaults to false.
  const char *legacy = "{\"selectedId\":\"reZero-rem\"}";
  nlohmann::json jold;
  {
    std::istringstream iss(legacy);
    iss >> jold;
  }
  doki::DokiConfig rt2;
  rt2.selected_id = jold.value("selectedId", std::string());
  rt2.live_nav_colorizer_enabled = jold.value("liveNavColorizerEnabled", false);
  CHECK(rt2.selected_id == "reZero-rem", "legacy selectedId preserved\n");
  CHECK(rt2.live_nav_colorizer_enabled == false,
        "missing liveNavColorizerEnabled defaults false\n");
}

// Reverse check: every emitted "@def name" must be referenced by at least
// one "${name}" consumer in the same CSS body. Catches dead variables that
// refs_resolved() cannot see (refs only looks at the forward direction).
static bool defs_used(const std::string &css)
{
  size_t pos = 0;
  bool ok = true;
  while ( (pos = css.find("@def ", pos)) != std::string::npos )
  {
    size_t name_start = pos + 5;
    size_t name_end = css.find(' ', name_start);
    if ( name_end == std::string::npos ) return false;
    std::string name = css.substr(name_start, name_end - name_start);
    if ( css.find("${" + name + "}") == std::string::npos )
    {
      doki::msg_log("    unused @def %s\n", name.c_str());
      ok = false;
    }
    pos = name_end;
  }
  return ok;
}

// Catalog-level invariants. These are the tests the generator and
// runtime are expected to satisfy together. They do not depend on
// any specific theme name.
static void catalog_invariants_test()
{
  doki::msg_log("catalog invariants:\n");

  ThemeRegistry reg;
  size_t loaded = load_catalog_for_tests(reg);
  if ( loaded == 0 )
  {
    doki::msg_log("  (no catalog deployed; skipping catalog-level invariants)\n");
    return;
  }

  // 1. The catalog must have a healthy theme count.
  CHECK(loaded >= 10,
        "catalog has a reasonable theme count (%u >= 10)\n", (uint)loaded);

  std::set<std::string> seen_ids;
  std::set<std::string> seen_sticker_paths;
  std::set<std::string> seen_wallpaper_paths;

  for ( const auto &t : reg.themes() )
  {
    // 2. Every theme has its core fields.
    CHECK(!t.id.empty(),                "%s: id is set\n", t.displayName.c_str());
    CHECK(!t.name.empty(),              "%s: name is set\n", t.displayName.c_str());
    CHECK(!t.displayName.empty(),       "%s: displayName is set\n", t.displayName.c_str());
    CHECK(t.has_color("baseBackground"), "%s: baseBackground present\n", t.displayName.c_str());

    // 3. IDs are unique.
    bool id_new = seen_ids.insert(t.id).second;
    CHECK(id_new, "id '%s' (%s) is unique\n",
          t.id.c_str(), t.displayName.c_str());

    // 4. Sticker remote path is well-formed and unique-per-theme. Themes may
    //    ship without artwork (repo-local palette definitions), so these
    //    checks only apply when a sticker / wallpaper is declared.
    if ( t.sticker.valid() )
    {
      CHECK(!t.sticker.remote_path.empty(),
            "%s: sticker remote_path populated ('%s')\n",
            t.displayName.c_str(), t.sticker.remote_path.c_str());
      CHECK(t.sticker.remote_path.rfind("stickers/vscode/", 0) == 0,
            "%s: sticker remote_path starts with stickers/vscode/ ('%s')\n",
            t.displayName.c_str(), t.sticker.remote_path.c_str());
      bool stk_new = seen_sticker_paths.insert(t.sticker.remote_path).second;
      CHECK(stk_new, "sticker remote_path '%s' is unique\n",
            t.sticker.remote_path.c_str());
    }

    // 5. Wallpaper remote path uses the transparent variant.
    if ( t.background.valid() )
    {
      CHECK(!t.background.remote_path.empty(),
            "%s: background remote_path populated ('%s')\n",
            t.displayName.c_str(), t.background.remote_path.c_str());
      CHECK(t.background.remote_path.rfind("backgrounds/wallpapers/transparent/", 0) == 0,
            "%s: background remote_path uses transparent variant ('%s')\n",
            t.displayName.c_str(), t.background.remote_path.c_str());
      bool wall_new = seen_wallpaper_paths.insert(t.background.remote_path).second;
      CHECK(wall_new, "background remote_path '%s' is unique\n",
            t.background.remote_path.c_str());
    }

    // 6. Reject traversal / absolute URLs in remote paths.
    auto check_safe = [](const std::string &p) -> bool
    {
      return p.find("..") == std::string::npos
          && p.find('\\') == std::string::npos
          && p.find("://") == std::string::npos;
    };
    CHECK(check_safe(t.sticker.remote_path),
          "%s: sticker remote_path has no traversal/backslash/absolute URL\n",
          t.displayName.c_str());
    CHECK(check_safe(t.background.remote_path),
          "%s: background remote_path has no traversal/backslash/absolute URL\n",
          t.displayName.c_str());
  }
}

// Spot-check the four well-known themes from the plan. These are
// upstream names that should always be present in the catalog.
static void known_themes_test()
{
  doki::msg_log("known themes:\n");

  ThemeRegistry reg;
  if ( load_catalog_for_tests(reg) == 0 ) return;

  struct Probe
  {
    const char *name;
    const char *sticker_path;
    const char *wallpaper_path;
  };
  Probe probes[] = {
    { "Rem",
      "stickers/vscode/reZero/rem/rem.png",
      "backgrounds/wallpapers/transparent/rem.png" },
    { "Zero Two Dark Obsidian",
      "stickers/vscode/franxx/zeroTwo/obsidian/zero_two_obsidian.png",
      "backgrounds/wallpapers/transparent/zero_two_obsidian.png" },
    { "Zero Two Light Sakura",
      "stickers/vscode/franxx/zeroTwo/sakura/zero_two_sakura.png",
      "backgrounds/wallpapers/transparent/zero_two_sakura.png" },
    { "Darkness Dark",
      "stickers/vscode/konoSuba/darkness/dark/darkness_dark.png",
      "backgrounds/wallpapers/transparent/darkness_dark.png" },
    { "Darkness Light",
      "stickers/vscode/konoSuba/darkness/light/darkness_light.png",
      "backgrounds/wallpapers/transparent/darkness_light.png" },
  };

  for ( const auto &p : probes )
  {
    bool found = false;
    for ( const auto &t : reg.themes() )
    {
      if ( t.name == p.name )
      {
        found = true;
        CHECK(t.sticker.remote_path == p.sticker_path,
              "%s: sticker='%s' (expect '%s')\n",
              p.name, t.sticker.remote_path.c_str(), p.sticker_path);
        CHECK(t.background.remote_path == p.wallpaper_path,
              "%s: wallpaper='%s' (expect '%s')\n",
              p.name, t.background.remote_path.c_str(), p.wallpaper_path);
        break;
      }
    }
    CHECK(found, "%s: definition present in catalog\n", p.name);
  }
}

// CDN / asset manager invariants. These do not touch the network.
static void asset_manager_tests()
{
  doki::msg_log("asset manager:\n");

  // Remote path validation.
  CHECK(is_valid_remote_path(AssetKind::Sticker,
                             "stickers/vscode/reZero/rem/rem.png"),
        "valid sticker remote path accepted\n");
  CHECK(is_valid_remote_path(AssetKind::Wallpaper,
                             "backgrounds/wallpapers/transparent/darkness_dark.png"),
        "valid wallpaper remote path accepted\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker,
                              "backgrounds/wallpapers/transparent/darkness_dark.png"),
        "wallpaper path rejected for Sticker kind\n");
  CHECK(!is_valid_remote_path(AssetKind::Wallpaper,
                              "stickers/vscode/reZero/rem/rem.png"),
        "sticker path rejected for Wallpaper kind\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker, ""),
        "empty path rejected\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker,
                              "stickers/../etc/passwd"),
        "traversal rejected\n");
  CHECK(is_valid_remote_path(AssetKind::Sticker,
                             "stickers/vscode/a..b.png"),
        "internal double dots in a file name allowed\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker,
                              "stickers/vscode/./a.png"),
        "single-dot path segment rejected\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker,
                              "stickers\\windows\\path.png"),
        "backslash rejected\n");
  CHECK(!is_valid_remote_path(AssetKind::Sticker,
                              "https://evil.example/x.png"),
        "absolute URL rejected\n");
  CHECK(!is_valid_remote_path(AssetKind::Wallpaper,
                              "backgrounds/"),
        "empty file name rejected\n");

  // URL construction.
  CHECK(cdn_url_for(AssetKind::Sticker,
                    "stickers/vscode/reZero/rem/rem.png")
        == "https://doki.assets.unthrottled.io/stickers/vscode/reZero/rem/rem.png",
        "sticker URL built from authoritative host\n");
  CHECK(cdn_url_for(AssetKind::Wallpaper,
                    "backgrounds/wallpapers/transparent/darkness_dark.png")
        == "https://doki.assets.unthrottled.io/backgrounds/wallpapers/transparent/darkness_dark.png",
        "wallpaper URL built from authoritative host (transparent variant)\n");
  CHECK(cdn_url_for(AssetKind::Sticker, "https://evil.example/x.png").empty(),
        "invalid remote path returns empty URL\n");

  // Cache path selection.
  CHECK(cache_file_path(AssetKind::Sticker, "rem.png")
        == path_join(path_join(path_join(doki_root(), "cache"), "stickers"),
                     "rem.png"),
        "sticker cache path = $IDAUSR/doki-theme/cache/stickers/rem.png\n");
  CHECK(cache_file_path(AssetKind::Wallpaper, "rem.png")
        == path_join(path_join(path_join(doki_root(), "cache"), "wallpapers"),
                     "rem.png"),
        "wallpaper cache path = $IDAUSR/doki-theme/cache/wallpapers/rem.png\n");
  CHECK(cache_file_path(AssetKind::Sticker, "../escape.png").empty(),
        "traversal cache file name rejected\n");
  CHECK(!cache_file_path(AssetKind::Sticker, "a..b.png").empty(),
        "internal double dots in cache file name allowed\n");
  CHECK(cache_file_path(AssetKind::Sticker, "a/b.png").empty(),
        "slash in cache file name rejected\n");
  CHECK(cache_file_path(AssetKind::Sticker, "a:b.png").empty(),
        "alternate-data-stream colon rejected\n");
  CHECK(cache_file_path(AssetKind::Sticker, "NUL.png").empty(),
        "reserved Windows device name rejected\n");
}

// ThemeRegistry::upsert: same id replaces in-place; new id appends.
static void registry_upsert_test()
{
  doki::msg_log("registry upsert:\n");

  ThemeRegistry reg;

  DokiThemeDefinition a;
  a.id = "id-a";
  a.name = "OriginalA";
  a.displayName = "Original A";
  a.group = "Test";
  a.colors["baseBackground"] = "#101010";
  CHECK(!reg.upsert(a), "first upsert of id-a appends (returns false)\n");
  CHECK(reg.size() == 1, "size=1 after first append\n");
  CHECK(reg.get("id-a") != nullptr, "id-a present after append\n");
  CHECK(reg.get("id-a")->name == "OriginalA",
        "id-a name is the original\n");

  // Replace in place: same id, different name.
  DokiThemeDefinition a2;
  a2.id = "id-a";
  a2.name = "OverrideA";
  a2.displayName = "Override A";
  a2.group = "Test";
  a2.colors["baseBackground"] = "#202020";
  CHECK(reg.upsert(a2),
        "second upsert of same id-a replaces (returns true)\n");
  CHECK(reg.size() == 1,
        "size still 1 after replacement (no duplicate created)\n");
  CHECK(reg.get("id-a") != nullptr, "id-a still present after replace\n");
  CHECK(reg.get("id-a")->name == "OverrideA",
        "id-a name updated to OverrideA\n");
  CHECK(reg.get("id-a")->colors.at("baseBackground") == "#202020",
        "id-a colors replaced (baseBackground is now #202020)\n");

  // New id: append.
  DokiThemeDefinition b;
  b.id = "id-b";
  b.name = "BrandNewB";
  b.displayName = "Brand New B";
  b.group = "Test";
  b.colors["baseBackground"] = "#303030";
  CHECK(!reg.upsert(b), "upsert of new id-b appends (returns false)\n");
  CHECK(reg.size() == 2, "size=2 after second distinct id\n");
  CHECK(reg.get("id-b") != nullptr, "id-b present after append\n");

  // Same-id replacement must NOT create a hidden duplicate: scanning
  // the underlying vector for duplicates catches a regression where
  // upsert fell back to push_back instead of in-place replace.
  size_t count_a = 0;
  for ( const auto &t : reg.themes() )
    if ( t.id == "id-a" )
      ++count_a;
  CHECK(count_a == 1,
        "exactly one id-a entry exists after replacement (no duplicates)\n");
}

static void css_generation_test()
{
  doki::msg_log("css generation:\n");

  ThemeRegistry reg;
  load_registry_with_fallback(reg);
  if ( reg.empty() )
  {
    ++g_failures;
    doki::msg_log("  FAIL: no themes to generate CSS for\n");
    return;
  }

  bool dumped = false;
  for ( const auto &t : reg.themes() )
  {
    IdaPalette pal = map_theme(t);
    // Mirror the runtime: the Qt overlay is the only sticker renderer, so
    // the generated CSS never embeds a sticker. Wallpaper is still
    // CSS-driven and is enabled for themes that declare a background.
    CssOptions opt;
    if ( t.background.valid() )
    {
      opt.include_wallpaper = true;
      opt.wallpaper_file = "doki_wallpaper.png";
    }
    std::string css = generate_theme_css(t, pal, opt);

    int braces = 0;
    for ( char c : css ) { if ( c == '{' ) ++braces; else if ( c == '}' ) --braces; }

    bool ok = braces == 0
           && css.find(doki::kCssRevisionMarker) != std::string::npos
           && css.find("doki-def-fingerprint: "
                       + doki::definition_fingerprint(t)) != std::string::npos
           && css.find("@importtheme") != std::string::npos
           && css.find("CustomIDAMemo") != std::string::npos
           && css.find("qproperty-line-bg-default") != std::string::npos
           && css.find("navband_t") != std::string::npos
           && refs_resolved(css)
           && defs_used(css);

    // Phase 2-8: every new widget block must be emitted.
    bool phase28 = css.find("qproperty-line-fg-import-name") != std::string::npos
                && css.find("qproperty-line-fg-unknown-name") != std::string::npos
                && css.find("qproperty-line-fg-code-xref") != std::string::npos
                && css.find("qproperty-line-fg-opcode-byte") != std::string::npos
                && css.find("qproperty-line-bgovl-current-line") != std::string::npos
                && css.find("qproperty-line-pfx-current-item") != std::string::npos
                && css.find("qproperty-line-bg-bpt-enabled") != std::string::npos
                && css.find("qproperty-graph-bg-top") != std::string::npos
                && css.find("qproperty-graph-edge-yes") != std::string::npos
                && css.find("qproperty-line-fg-deref-code") != std::string::npos
                && css.find("TextArrows") != std::string::npos
                && css.find("TCpuRegs") != std::string::npos;

bool ida94 = css.find("CustomIDAMemo[debugging=\"true\"]") != std::string::npos
              && css.find("CustomIDAMemo[hints=\"true\"]") != std::string::npos
              // IDA drops a rule whose selector list mixes a bare widget
              // selector with its os-dark-theme variant, so the generated
              // blocks use the bare selector and keep separate variant blocks.
              && css.find("CustomIDAMemo\n{") != std::string::npos
              && css.find("CustomIDAMemo[os-dark-theme=\"true\"]\n{") != std::string::npos
              && css.find("CustomIDAMemo[os-dark-theme=\"true\"][debugging=\"true\"]") != std::string::npos
              && css.find("CustomIDAMemo[os-dark-theme=\"true\"][hints=\"true\"]") != std::string::npos
              && css.find("navband_t\n{") != std::string::npos
              && css.find("text_area_t\n{") != std::string::npos
              && css.find("TCpuRegs\n{") != std::string::npos
              && css.find("syntax_color_t\n{") != std::string::npos
              && css.find("log_widget_t\n{") != std::string::npos
              && css.find("xref_tree_t\n{") != std::string::npos
              && css.find("QWidget#doki_sticker_overlay") != std::string::npos
              && css.find("qproperty-line-fg-error              : ${doki_error};") != std::string::npos
              && css.find("qproperty-line-pfx-libfunc") != std::string::npos
              && css.find("qproperty-line-bg-highlight-8") != std::string::npos
              && css.find("qproperty-graph-node-frame-group") != std::string::npos
              && css.find("qproperty-graph-edge-no") != std::string::npos
              && css.find("qproperty-hl-lumina-function") != std::string::npos
              && css.find("chooser_widget_t") != std::string::npos
              && css.find("qproperty-highlight-bg-default") != std::string::npos
              && css.find("qproperty-cut-text-color-default") != std::string::npos
              && css.find("log_widget_t") != std::string::npos
              && css.find("xref_tree_t") != std::string::npos
              && css.find("JumpAnywhereDialog") != std::string::npos
              && css.find("GraphMiniView") != std::string::npos
              && css.find("qproperty-crosshairs") != std::string::npos
              && css.find("TChooser\n{") != std::string::npos
              && css.find("diff_fringe_t\n{") != std::string::npos
              && css.find("qproperty-highlight-bg-diff-region-pick") != std::string::npos
              && css.find("qproperty-diff-region-pick") != std::string::npos
              && css.find("qproperty-keyword1-weight : 1;") != std::string::npos
              && css.find("xg_view_t") != std::string::npos
              && css.find("qproperty-bpt-possible") != std::string::npos
              && css.find("xref_graph_widget_t QWidget") != std::string::npos;

    // Phase 9: Qt chrome overrides.
    bool phase9 = css.find("QToolBar, QMenuBar, QMenuBar::item") != std::string::npos
               && css.find("QGroupBox") != std::string::npos
               && css.find("QToolTip") != std::string::npos;

    // Phase 11: broad Qt / IDA background coverage and IDA 9.4
    // qproperty name corrections.
    bool phase11 = css.find("QWidget\n{\n    background-color: ${doki_window_bg};")
                       != std::string::npos
               && css.find("QTextEdit, QPlainTextEdit\n{") != std::string::npos
               && css.find("DockWidgetTitle[active=\"true\"]") != std::string::npos
               && css.find("DockAreaDragTitle") != std::string::npos
               && css.find("DockWidget > QWidget > QAbstractButton")
                       != std::string::npos
               && css.find("QTabBar::tab") != std::string::npos
               && css.find("QTableView\n{") != std::string::npos
               && css.find("QTableCornerButton::section") != std::string::npos
               && css.find("QScrollBar\n{") != std::string::npos
               && css.find("QScrollBar::handle") != std::string::npos
               && css.find("QPushButton:default") != std::string::npos
               && css.find("QComboBox:!editable") != std::string::npos
               && css.find("QTreeView::item:selected") != std::string::npos
               && css.find("QTreeView::branch:selected") != std::string::npos
               && css.find("QListView::item:selected") != std::string::npos
               && css.find("@def doki_window_bg ") != std::string::npos
               && css.find("@def doki_selection_bg ") != std::string::npos;

    // IDA 9.4 qproperty names: xref_tree uses tree-background-color +
    // search-match-color (not tree-bg / search-match), and xg_view uses
    // edge-default / edge-highlighted / viewer-bg (not just edge).
    bool ida94_props =
           css.find("qproperty-tree-background-color") != std::string::npos
        && css.find("qproperty-search-match-color") != std::string::npos
        && css.find("qproperty-edge-default") != std::string::npos
        && css.find("qproperty-edge-highlighted") != std::string::npos
        && css.find("qproperty-viewer-bg") != std::string::npos
        && css.find("qproperty-path-waypoint-border") != std::string::npos
        && css.find("qproperty-path-spine-border") != std::string::npos;

    // xref_graph_widget_t QWidget rule (IDA 9.4 line 665).
    bool xref_graph_bg = css.find("xref_graph_widget_t QWidget")
                           != std::string::npos;

    // Phase 1 split: the editor-accent var exists and at least one
    // qproperty consumes it (so refs_resolved above also catches it, but a
    // positive check on a real consumer is more diagnostic on failure).
    bool phase1 = css.find("@def doki_eaccent") != std::string::npos
               && css.find("qproperty-line-fg-code-xref          : ${doki_eaccent};")
                      != std::string::npos
               && css.find("qproperty-code-reference-color       : ${doki_eaccent};")
                      != std::string::npos;

CHECK(phase28, "Phase 2-8 selectors emitted for %s\n", t.displayName.c_str());
    CHECK(ida94, "IDA 9.4 expanded selectors emitted for %s\n", t.displayName.c_str());
    CHECK(phase9,  "Phase 9 Qt chrome emitted for %s\n",   t.displayName.c_str());
    CHECK(phase11, "Phase 11 broad Qt chrome backgrounds emitted for %s\n",
          t.displayName.c_str());
    CHECK(ida94_props,
          "IDA 9.4 qproperty names (xref_tree / xg_view) emitted for %s\n",
          t.displayName.c_str());
    CHECK(xref_graph_bg,
          "xref_graph_widget_t QWidget bg rule emitted for %s\n",
          t.displayName.c_str());
    CHECK(phase1,  "Phase 1 accent split vars emitted for %s\n",
          t.displayName.c_str());

    CHECK(ok, "valid CSS for %s (%u bytes, braces balanced=%s)\n",
          t.displayName.c_str(), (uint)css.size(), braces == 0 ? "yes" : "NO");

    // CSS must NEVER emit a sticker background; the Qt overlay paints it.
    if ( t.sticker.valid() )
    {
      bool sticker_file_in_css =
          css.find("url(\"$RELPATH/" + t.sticker.name + "\")")
          != std::string::npos;
      CHECK(!sticker_file_in_css,
            "CSS does not embed sticker %s for %s (overlay renders it)\n",
            t.sticker.name.c_str(), t.displayName.c_str());
    }

    // Themes that declare a background get the wallpaper CSS treatment.
    if ( t.background.valid() )
    {
      bool wall_on_memo = false;
      auto memo_start = css.find("CustomIDAMemo\n{");
      auto memo_end   = css.find("\n}\n", memo_start);
      if ( memo_start != std::string::npos && memo_end != std::string::npos )
      {
        std::string memo_block = css.substr(memo_start, memo_end - memo_start);
        wall_on_memo = memo_block.find("doki_wallpaper.png") != std::string::npos;
      }

      bool wall_ok = wall_on_memo
                  && css.find("text_area_t") != std::string::npos
                  && css.find("text_area_t { background: transparent; }")
                       != std::string::npos
                  && css.find("doki_wallpaper.png") != std::string::npos;
      CHECK(wall_ok, "wallpaper on CustomIDAMemo + transparent pseudocode for %s\n",
            t.displayName.c_str());
    }

    // The only wallpaper file name referenced in CSS is the fixed
    // "doki_wallpaper.png". No raw sticker / source-name leakage.
    bool other_wall_ref = false;
    {
      size_t pos = 0;
      while ( (pos = css.find("url(\"$RELPATH/", pos)) != std::string::npos )
      {
        size_t end = css.find("\")", pos);
        if ( end == std::string::npos ) break;
        std::string ref = css.substr(pos + 14, end - (pos + 14));
        if ( ref != "doki_wallpaper.png" )
          other_wall_ref = true;
        pos = end + 2;
      }
    }
    CHECK(!other_wall_ref,
          "CSS only references doki_wallpaper.png in url() for %s\n",
          t.displayName.c_str());

    // Pseudocode/decompiler selectors must be present in every generated
    // theme, regardless of wallpaper, so syntax highlighting follows the
    // doki palette in the decompiler view.
    bool pseudo_ok = css.find("text_area_t") != std::string::npos
                  && css.find("syntax_color_t") != std::string::npos
                  && css.find("qproperty-keyword1-fg") != std::string::npos
                  && css.find("qproperty-function-name-color") != std::string::npos;
    CHECK(pseudo_ok, "pseudocode/decompiler color CSS emitted for %s\n",
          t.displayName.c_str());

    if ( !dumped )
    {
      doki::msg_log("--- sample theme.css (%s) ---\n%s--- end sample ---\n",
                    t.displayName.c_str(), css.c_str());
      dumped = true;
    }
  }
}

// ctext tag walker (ctext.cpp). The rewriter must only touch operator
// characters that are currently tagged COLOR_SYMBOL, must survive the tag
// escapes that carry no text (COLOR_ADDR payload, COLOR_ESC, COLOR_INV), and
// must be idempotent so re-running it after every text generation is safe.
static void ctext_split_test()
{
  doki::msg_log("pseudocode operator split:\n");

  const std::string on  = std::string(1, COLOR_ON)  + (char)COLOR_ALTOP;
  const std::string off = std::string(1, COLOR_OFF) + (char)COLOR_ALTOP;
  const std::string sym_on  = std::string(1, COLOR_ON)  + (char)COLOR_SYMBOL;
  const std::string sym_off = std::string(1, COLOR_OFF) + (char)COLOR_SYMBOL;

  CHECK(doki::split_operators_in_line("v0 = 1;") == "v0 = 1;",
        "untagged text is untouched\n");

  const std::string in = sym_on + "v0 = (a1 + 1);" + sym_off;
  const std::string want = sym_on + "v0 " + on + "=" + off + " (a1 "
                         + on + "+" + off + " 1);" + sym_off;
  const std::string got = doki::split_operators_in_line(in);
  CHECK(got == want, "operators re-tagged, brackets and separators kept\n");

  CHECK(doki::split_operators_in_line(got) == got,
        "second pass is a no-op (idempotent)\n");

  const std::string cmt = std::string(1, COLOR_ON) + (char)COLOR_AUTOCMT
                        + "// a = b + c"
                        + std::string(1, COLOR_OFF) + (char)COLOR_AUTOCMT;
  CHECK(doki::split_operators_in_line(cmt) == cmt,
        "operators inside another color span are left alone\n");

  const std::string addr = std::string(1, COLOR_ON) + (char)COLOR_ADDR
                         + "0000000080000001" + " x = 1;";
  CHECK(doki::split_operators_in_line(addr) == addr,
        "hidden address payload is not re-tagged\n");

  const std::string esc = sym_on + "a" + std::string(1, COLOR_ESC) + "+"
                        + " b" + sym_off;
  CHECK(doki::split_operators_in_line(esc) == esc,
        "COLOR_ESC-quoted character is literal text\n");

  // A line that ends on a bare COLOR_ON must not read past the end: the
  // trailing escape is copied through untouched.
  const std::string truncated = sym_on + "a = 1" + std::string(1, COLOR_ON);
  CHECK(doki::split_operators_in_line(truncated)
          == sym_on + "a " + on + "=" + off + " 1" + std::string(1, COLOR_ON),
        "truncated trailing tag is copied through\n");
}

bool run_selftest()
{
  g_failures = 0;
  doki::msg_log("=== self-test begin ===\n");
  (void)color_conversion_tests();
  catalog_invariants_test();
  known_themes_test();
  palette_completeness_test();
  echidna_specific_test();
  monokai_specific_test();
  asset_manager_tests();
  registry_upsert_test();
  config_round_trip_test();
  css_generation_test();
  ctext_split_test();
  doki::msg_log("=== self-test %s (%d failure(s)) ===\n",
                g_failures == 0 ? "PASSED" : "FAILED", g_failures);
  return g_failures == 0;
}

#undef CHECK

} // namespace doki
