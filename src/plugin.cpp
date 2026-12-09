//----------------------------------------------------------------------------
// Doki Theme for IDA Pro - plugin entry point and controller.
//
// The plugin context owns the theme registry and the runtime applier, exposes
// the menu actions (IDokiActions), and routes run().
//----------------------------------------------------------------------------
// nlohmann/json must be included BEFORE any IDA SDK header because the
// SDK's pro.h #defines snprintf to dont_use_snprintf, which would break
// nlohmann/json's serializer. theme.h pulls nlohmann/json in, so we
// include our own headers first.
// <fstream>/<sstream> must come BEFORE any IDA SDK header so the SDK's
// pro.h #defines of fgetc->dont_use_fgetc / fputc->dont_use_fputc don't
// break the standard headers.
#include <fstream>
#include <sstream>
#include <chrono>
#include <exception>

#if DOKI_HAS_EMBEDDED_CATALOG
// Generated at configure time by cmake/embed_file.cmake (driven by the
// DOKI_EMBED_CATALOG option). When embedding is enabled this is the
// runtime source of truth for the catalog; the on-disk copy in
// $IDAUSR/doki-theme/theme_catalog.json is ignored.
#include "theme_catalog_embed.hpp"
#endif

#include "doki/assets.h"
#include "doki/fs.h"
#include "doki/log.h"
#include "doki/registry.h"
#include "doki/theme.h"
#include "doki/paths.h"
#include "doki/selftest.h"
#include "doki/installer.h"
#include "doki/apply.h"
#include "doki/ui.h"
#include "doki/config.h"
#include "doki/css.h"

#include <ida.hpp>
#include <idp.hpp>
#include <loader.hpp>
#include <kernwin.hpp>
#include <pro.h>
#include <diskio.hpp>

#include <algorithm>
#include <vector>

// Single definition of the verbose-logging flag declared in log.h.
bool doki::g_verbose = false;

// Forward-declare helpers implemented below plugin.cpp's own class
// (kept outside the class so they don't depend on the IDA SDK's
// diskio include order in this header).
namespace doki
{
  // Marker added to every generated theme.css. Bump this whenever the
  // generated stylesheet changes in a way existing installations must pick
  // up (qproperty renames, dark-mode selector fixes, etc.). Plugin init
  // uses it to detect a stale CSS file and regenerate it in place.
  static constexpr const char *kCssMigrationMarker = doki::kCssRevisionMarker;

  // Returns true when the installed theme.css for `def` is missing, lacks
  // the current revision marker, or references a wallpaper PNG that is no
  // longer on disk. Caller uses this to re-run install_theme() in place.
  static bool installed_theme_css_is_stale(const DokiThemeDefinition &def)
  {
    std::string folder = doki::path_join(doki::themes_dir(),
                                         doki::theme_name_for(def));
    std::string css_path = doki::path_join(folder, "theme.css");
    std::ifstream ifs(doki::fs_path(css_path), std::ios::binary);
    if ( !ifs )
      return true; // not installed yet -> treat as stale (will install)
    std::stringstream ss;
    ss << ifs.rdbuf();
    const std::string body = ss.str();
    if ( body.empty()
      || body.find(kCssMigrationMarker) == std::string::npos )
      return true;
    // Definitions change inside plugin builds too (new colors, new
    // idaOverrides); a matching revision marker alone would keep the old CSS.
    const std::string fingerprint =
        "doki-def-fingerprint: " + doki::definition_fingerprint(def);
    if ( body.find(fingerprint) == std::string::npos )
      return true;
    // A theme.css that still references the wallpaper must have the file
    // beside it; otherwise IDA paints no wallpaper and no apply may happen.
    if ( body.find("doki_wallpaper.png") != std::string::npos )
    {
      std::error_code ec;
      const std::string wall = doki::path_join(folder, "doki_wallpaper.png");
      const std::filesystem::path wp = doki::fs_path(wall);
      if ( !std::filesystem::is_regular_file(wp, ec)
        || std::filesystem::file_size(wp, ec) == 0 || ec
        || !doki::is_decodable_png_file(wall) )
        return true;
    }
    return false;
  }
}

//----------------------------------------------------------------------------
// Plugin context object. One instance per IDA session (PLUGIN_MULTI).
//----------------------------------------------------------------------------
struct doki_plugin_t : public plugmod_t, public doki::IDokiActions
{
  doki_plugin_t()
  {
    // Catalog is the official theme source. After it loads we layer in
    // any user-supplied custom definitions dropped into
    // $IDAUSR/doki-theme/definitions/; those override catalog entries
    // with the same id (via ThemeRegistry::upsert).
    size_t loaded = 0;

#if DOKI_HAS_EMBEDDED_CATALOG
    // Embedded wins: no disk read for the catalog, no on-disk catalog
    // file is consulted on the success path. The on-disk copy is no
    // longer deployed (see tools/deploy.ps1 and tools/package.ps1).
    loaded = m_registry.load_catalog_from_memory(
        reinterpret_cast<const char *>(doki::theme_catalog_json),
        doki::theme_catalog_json_len,
        "embedded theme_catalog.json");
#else
    // Local-dev / disabled-embedding path: read the catalog from disk.
    loaded = m_registry.load_catalog(doki::catalog_path());
#endif

    if ( loaded == 0 )
    {
      // Offline / first-run fallback: legacy hand-maintained bundled
      // definitions under $IDAUSR/doki-theme/definitions/ still work
      // when embedding is disabled or the embedded blob failed to parse.
      m_registry.load_dir(doki::definitions_dir());
    }
    else
    {
      // Optional custom override directory. We use upsert() so a custom
      // definition with the same id as a catalog entry actually
      // REPLACES the catalog entry in-place; the picker then shows
      // exactly one theme for that id. New ids are appended.
      std::string customDir = doki::definitions_dir();
      if ( doki::is_dir(customDir) )
      {
        struct collector_t : public file_enumerator_t
        {
          std::vector<std::string> files;
          int visit_file(const char *file) override
          {
            files.push_back(file);
            return 0; // keep going
          }
        } collector;
        char answer[QMAXPATH];
        enumerate_files(answer, sizeof(answer), customDir.c_str(),
                        "*.json", collector);
        std::sort(collector.files.begin(), collector.files.end());
        size_t replaced = 0, added = 0;
        for ( const std::string &p : collector.files )
        {
          doki::DokiThemeDefinition def;
          std::string err;
          if ( doki::load_definition(p.c_str(), &def, &err) )
          {
            if ( m_registry.upsert(def) )
              ++replaced;
            else
              ++added;
          }
          else
            doki::msg_log("custom def skipped '%s': %s\n",
                          p.c_str(), err.c_str());
        }
        if ( replaced || added )
          doki::msg_log("custom defs: %u replaced, %u added\n",
                        (uint)replaced, (uint)added);
      }
    }
    m_cfg = doki::load_config();

    // "Random character" must differ across sessions; a fixed LCG seed would
    // replay the same sequence after every IDA restart.
    m_rng = (uint32)std::chrono::system_clock::now()
                .time_since_epoch().count();

    // Capture the user's pre-doki theme once, so "Restore default" is faithful.
    std::string active = doki::current_theme();
    if ( m_cfg.original_theme.empty()
      && active.compare(0, 5, "doki-") != 0 )
    {
      m_cfg.original_theme = active.empty() ? "default" : active;
      doki::save_config(m_cfg);
    }

    doki::register_actions(this, this);
    doki::msg_log("loaded (v%s, SDK %d) - %u theme(s)\n",
                  DOKI_VERSION, IDA_SDK_VERSION, (uint)m_registry.size());

    // Re-apply the last selected character automatically.
    if ( !m_cfg.selected_id.empty() )
    {
      const doki::DokiThemeDefinition *t = m_registry.get(m_cfg.selected_id);
      if ( t != nullptr )
      {
        // Keep the runtime cursors in sync with the persisted selection.
        // Without this, "Next character" restarts from index 0 after every
        // IDA restart, and toggles after Restore default have no theme to
        // fall back to (m_last_applied_id stays empty).
        m_last_applied_id = t->id;
        for ( size_t i = 0; i < m_registry.size(); ++i )
        {
          if ( m_registry.themes()[i].id == t->id )
          {
            m_current = i;
            break;
          }
        }

        // One-time CSS migration. If the on-disk theme.css predates the
        // Phase 11 broad-chrome / renamed-qproperty changes, the existing
        // IDA theme folder is stale: it lacks the new @def markers, the
        // broad Qt selectors, and the IDA 9.4-correct qproperty names.
        // Re-install once to refresh the file in place; thereafter the
        // existing apply_live_only fast-path is used (which does no
        // disk I/O).
        if ( installed_theme_css_is_stale(*t) )
        {
          doki::msg_log("  detected stale theme.css for %s; "
                        "regenerating in place.\n", t->displayName.c_str());
          doki::install_theme(*t, /*activate=*/false,
                              m_cfg.sticker_enabled,
                              m_cfg.wallpaper_enabled,
                              /*allow_download=*/false);
        }

        // Auto-restore: set up the live nav colorizer and sticker overlay
        // for the already-activated theme without touching the install
        // pipeline (no network fetch on plugin init). The generated CSS
        // theme stays active from the previous session.
        m_applier.apply_live_only(*t, m_cfg.sticker_enabled,
                              m_cfg.live_nav_colorizer_enabled);
        doki::msg_log("restored last character: %s\n", t->displayName.c_str());
      }
    }
  }

  virtual ~doki_plugin_t()
  {
    // Cross-cutting invariant: leave IDA exactly as we found it.
    doki::unregister_actions();
    m_applier.shutdown();            // restore the nav colorizer
    // The live-nav-colorizer toggle (and sticker / wallpaper toggles)
    // are intentionally NOT reset on plugin unload: they are user
    // preferences that should survive unloading and reloading the
    // plugin. Only `selected_id` is cleared by `restore_default`.
    doki::msg_log("unloaded\n");
  }

  //--- IDokiActions ---------------------------------------------------------
  virtual void open_picker() override
  {
    const ssize_t deflt = m_current < m_registry.size()
                        ? (ssize_t)m_current : 0;
    ssize_t i = doki::choose_theme(m_registry, deflt);
    if ( i >= 0 )
      apply_index((size_t)i);
  }

  virtual void apply_random() override
  {
    if ( m_registry.empty() )
      return;
    m_rng = m_rng * 1664525u + 1013904223u;       // LCG
    apply_index(m_rng % m_registry.size());
  }

  virtual void apply_next() override
  {
    if ( m_registry.empty() )
      return;
    // With no applied theme yet, "next" should start at the first entry,
    // not skip it because m_current defaults to 0.
    const size_t next = m_last_applied_id.empty()
                      ? 0 : (m_current + 1) % m_registry.size();
    apply_index(next);
  }

  virtual void toggle_sticker() override
  {
    m_cfg.sticker_enabled = !m_cfg.sticker_enabled;
    doki::save_config(m_cfg);
    const bool applied = reapply_current();
    doki::sync_action_checked("doki:toggle_sticker", m_cfg.sticker_enabled);
    if ( applied )
      doki::msg_log("sticker %s\n", m_cfg.sticker_enabled ? "enabled" : "disabled");
    else
      doki::msg_log("sticker preference saved; it will take effect once a "
                    "Doki theme is applied.\n");
  }

  virtual void toggle_wallpaper() override
  {
    m_cfg.wallpaper_enabled = !m_cfg.wallpaper_enabled;
    doki::save_config(m_cfg);
    const bool applied = reapply_current();
    doki::sync_action_checked("doki:toggle_wallpaper", m_cfg.wallpaper_enabled);
    if ( applied )
      doki::msg_log("wallpaper %s\n", m_cfg.wallpaper_enabled ? "enabled" : "disabled");
    else
      doki::msg_log("wallpaper preference saved; it will take effect once a "
                    "Doki theme is applied.\n");
  }

  virtual void toggle_live_nav_colorizer() override
  {
    m_cfg.live_nav_colorizer_enabled = !m_cfg.live_nav_colorizer_enabled;
    doki::save_config(m_cfg);

    // The live nav colorizer toggle is a purely runtime flag; it does NOT
    // require a theme-folder rewrite (no CSS / wallpaper / asset needs to
    // change). Route through set_live_nav_colorizer_enabled() directly so
    // we avoid install_theme()'s disk-write spike on every click. The
    // applier itself is a no-op if no theme has ever been applied
    // (m_has_palette guard inside update_colorizer_state).
    const doki::DokiThemeDefinition *t =
        m_registry.get(m_cfg.selected_id);
    if ( t != nullptr )
      m_applier.set_live_nav_colorizer_enabled(m_cfg.live_nav_colorizer_enabled);
    else
      doki::msg_log("live nav colorizer toggle saved; no Doki theme is "
                    "currently applied (will take effect when one is).\n");

    doki::sync_action_checked("doki:toggle_live_nav_colorizer",
                              m_cfg.live_nav_colorizer_enabled);
    doki::msg_log("live nav colorizer %s\n",
                  m_cfg.live_nav_colorizer_enabled ? "enabled" : "disabled");
  }

  //--- IDokiActions state accessors (for menu checkmarks) --------------------
  virtual bool is_sticker_enabled() override               { return m_cfg.sticker_enabled; }
  virtual bool is_wallpaper_enabled() override             { return m_cfg.wallpaper_enabled; }
  virtual bool is_live_nav_colorizer_enabled() override    { return m_cfg.live_nav_colorizer_enabled; }

  virtual void restore_default() override
  {
    m_applier.shutdown();                          // drop our nav colorizer
    const std::string orig = m_cfg.original_theme.empty()
                           ? std::string("default") : m_cfg.original_theme;
    doki::activate_theme(orig);
    m_cfg.selected_id.clear();
    doki::save_config(m_cfg);
    doki::msg_log("restored '%s' (restart to fully apply).\n", orig.c_str());
  }

  //--- run ------------------------------------------------------------------
  virtual bool idaapi run(size_t arg) override
  {
    switch ( arg )
    {
      case 1: return doki::run_selftest();         // dev: self-test
      case 2: return install_all();                // dev: install all
      case 3: apply_random(); return true;         // dev: apply one live
      default: open_picker(); return true;         // normal: the picker
    }
  }

private:
  void apply_index(size_t i)
  {
    if ( i >= m_registry.size() )
      return;
    const doki::DokiThemeDefinition &t = m_registry.themes()[i];
    if ( !m_applier.apply(t,
                          /*activate=*/true,
                          m_cfg.sticker_enabled,
                          m_cfg.wallpaper_enabled,
                          m_cfg.live_nav_colorizer_enabled) )
    {
      doki::msg_log("  apply failed; keeping previous selection.\n");
      return;
    }
    m_current = i;
    m_cfg.selected_id = t.id;
    m_last_applied_id = t.id;
    doki::save_config(m_cfg);
  }

  // Re-apply the currently selected theme (used by the toggles).
  // If selected_id is empty (e.g. after restore_default), fall back to the
  // last successfully applied theme so toggles still take effect.
  // Returns false (and logs once) when no theme can be resolved, so callers
  // can show a user-friendly message instead of silently doing nothing.
  bool reapply_current()
  {
    const doki::DokiThemeDefinition *t = m_registry.get(m_cfg.selected_id);
    if ( t == nullptr && !m_last_applied_id.empty() )
      t = m_registry.get(m_last_applied_id);
    if ( t == nullptr )
    {
      static bool s_warned = false;
      if ( !s_warned )
      {
        doki::msg_log("  no Doki theme selected; toggle had no visible "
                      "effect. Use Edit > Plugins > Doki Theme to pick a "
                      "character first.\n");
        s_warned = true;
      }
      return false;
    }
    // Toggles do not change the active IDA theme; they only re-install the
    // assets and refresh the live nav colorizer. If the selected theme was
    // cleared by Restore default, keep the runtime colorizer off even when
    // the persisted preference is enabled.
    const bool selected_active = m_registry.get(m_cfg.selected_id) != nullptr;
    if ( !m_applier.apply(*t,
                          /*activate=*/false,
                          m_cfg.sticker_enabled,
                          m_cfg.wallpaper_enabled,
                          m_cfg.live_nav_colorizer_enabled && selected_active) )
      return false;
    m_last_applied_id = t->id;
    return true;
  }

  bool install_all()
  {
    for ( const auto &t : m_registry.themes() )
      doki::install_theme(t, /*activate=*/false);
    doki::msg_log("installed %u theme(s).\n", (uint)m_registry.size());
    return true;
  }

  doki::ThemeRegistry m_registry;
  doki::ThemeApplier  m_applier;
  doki::DokiConfig    m_cfg;
  size_t              m_current = 0;
  uint32              m_rng = 0x9e3779b9u;
  // Last successfully applied theme id. Survives restore_default() (which clears
  // selected_id) so toggles like the sticker / wallpaper still have a theme
  // to reapply against after a restore.
  std::string         m_last_applied_id;
};

//----------------------------------------------------------------------------
static plugmod_t *idaapi init()
{
  try
  {
    return new doki_plugin_t;
  }
  catch ( const std::exception &e )
  {
    doki::unregister_actions();
    doki::msg_log("initialization failed: %s\n", e.what());
  }
  catch ( ... )
  {
    doki::unregister_actions();
    doki::msg_log("initialization failed: unknown exception\n");
  }
  return nullptr;
}

//----------------------------------------------------------------------------
plugin_t PLUGIN =
{
  IDP_INTERFACE_VERSION,
  PLUGIN_MULTI,                 // multi-instance, modern lifecycle
  init,                         // init -> returns the context object
  nullptr,                      // term  (unused with PLUGIN_MULTI)
  nullptr,                      // run   (handled by plugmod_t::run)
  "Doki Theme - anime character themes (color palettes + stickers) for IDA",
  "Doki Theme for IDA\n"
  "Brings the doki-theme experience to IDA Pro.",
  "Doki Theme",                 // name shown in Edit > Plugins
  nullptr                       // no global hotkey (picker is menu-driven)
};
