//----------------------------------------------------------------------------
// Doki Theme - overlay implementation.
//
// All Qt-using code is guarded by is_idaq() so the plugin can still be
// loaded in tty_idalib contexts (where there is no Qt at all) without
// touching Qt symbols. In tty mode, the overlay is a no-op.
//----------------------------------------------------------------------------
#include "doki/overlay.h"

#include "doki/assets.h"
#include "doki/log.h"
#include "doki/paths.h"

#include <ida.hpp>
#include <kernwin.hpp>

#include <QtWidgets>
#include <QApplication>
#include <QFileInfo>
#include <QString>
#include <QTimer>

#include <algorithm>
#include <functional>

namespace doki
{

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

namespace
{

// Map our anchor string to a placement flag.
enum class Anchor
{
  Center,
  Left,
  Right,
  Top,
  Bottom
};

Anchor parse_anchor(const std::string &s)
{
  if ( s == "center" ) return Anchor::Center;
  if ( s == "left" )   return Anchor::Left;
  if ( s == "right" )  return Anchor::Right;
  if ( s == "top" )    return Anchor::Top;
  if ( s == "bottom" ) return Anchor::Bottom;
  return Anchor::Bottom; // default: bottom-right corner
}

// Compute the destination rect for the sticker inside `bounds` (the
// overlay's geometry). The sticker is painted at its NATIVE pixel size
// (no scaling) and positioned at the chosen anchor. The overlay widget
// itself is larger than the sticker; only the part of the overlay that
// covers the sticker draws anything because paintEvent is a no-op outside
// the destination rect.
QRect compute_dest_rect(const QRect &bounds,
                        const QSize &pix_size,
                        Anchor anchor,
                        int margin)
{
  if ( bounds.isEmpty() || pix_size.isEmpty() )
    return QRect();

  const int w = pix_size.width();
  const int h = pix_size.height();

  int x = 0, y = 0;
  switch ( anchor )
  {
    case Anchor::Center:
      x = bounds.x() + (bounds.width()  - w) / 2;
      y = bounds.y() + (bounds.height() - h) / 2;
      break;
    case Anchor::Left:
      x = bounds.x() + margin;
      y = bounds.y() + margin;
      break;
    case Anchor::Right:
      x = bounds.x() + bounds.width()  - w - margin;
      y = bounds.y() + margin;
      break;
    case Anchor::Top:
      x = bounds.x() + (bounds.width()  - w) / 2;
      y = bounds.y() + margin;
      break;
    case Anchor::Bottom:
      x = bounds.x() + bounds.width() - w - margin;
      y = bounds.y() + bounds.height() - h - margin;
      break;
  }
  return QRect(x, y, w, h);
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// DokiStickerOverlayWidget
// ---------------------------------------------------------------------------

DokiStickerOverlayWidget::DokiStickerOverlayWidget(QWidget *parent)
  : QWidget(parent)
{
  // Transparent overlay: paint only the pixmap alpha, never block input.
  // The generated theme.css contains a broad `QWidget` background rule; a
  // widget-local stylesheet (plus the matching objectName rule in the theme)
  // keeps that rule from painting an opaque rectangle over the listing.
  setObjectName(QStringLiteral("doki_sticker_overlay"));
  setStyleSheet(QStringLiteral("background: transparent; border: none;"));
  setAttribute(Qt::WA_TransparentForMouseEvents, true);
  setAttribute(Qt::WA_NoSystemBackground,       true);
  setAttribute(Qt::WA_TranslucentBackground,    true);
  setAutoFillBackground(false);
  setFocusPolicy(Qt::NoFocus);
  hide();
}

void DokiStickerOverlayWidget::set_sticker(const QString &png_path,
                                           const std::string &anchor)
{
  m_anchor = anchor;
  m_pixmap_path = png_path;

  if ( png_path.isEmpty() || !QFileInfo(png_path).isFile() )
  {
    m_pixmap = QPixmap();
    update();
    hide();
    return;
  }

  m_pixmap = QPixmap(png_path);
  if ( m_pixmap.isNull() )
  {
    doki::msg_log("  overlay: failed to load sticker '%s'\n",
                  png_path.toUtf8().constData());
    hide();
    return;
  }

  // First time we get a valid sticker: show ourselves.
  if ( m_target )
  {
    sync_visibility();
  }
  update();
}

void DokiStickerOverlayWidget::set_target(QWidget *target)
{
  if ( m_target == target )
  {
    update_geometry();
    return;
  }

  if ( m_target )
    m_target->removeEventFilter(this);

  m_target = target;
  if ( m_target )
  {
    setParent(m_target);
    m_target->installEventFilter(this);
  }
  else
  {
    setParent(nullptr);
  }
  update_geometry();
}

void DokiStickerOverlayWidget::update_geometry()
{
  // QPointer guard: m_target may have been destroyed between event filter
  // callbacks if IDA tore down the view underneath us.
  if ( m_target.isNull() )
  {
    m_target = nullptr;
    hide();
    return;
  }
  // Cover the full target rect.
  setGeometry(m_target->rect());
  raise();
  sync_visibility();
  update();
}

void DokiStickerOverlayWidget::sync_visibility()
{
  const bool want = m_target != nullptr
                 && m_target->isVisible()
                 && !m_pixmap.isNull();
  if ( want )
  {
    if ( !isVisible() ) show();
    raise();
  }
  else
  {
    if ( isVisible() ) hide();
  }
}

void DokiStickerOverlayWidget::clear_sticker()
{
  m_pixmap = QPixmap();
  m_pixmap_path.clear();
  update();
  hide();
}

void DokiStickerOverlayWidget::clear_target()
{
  if ( m_target )
  {
    m_target->removeEventFilter(this);
    m_target = nullptr;
  }
  setParent(nullptr);
  hide();
}

void DokiStickerOverlayWidget::paintEvent(QPaintEvent *)
{
  if ( m_pixmap.isNull() )
    return;

  QPainter p(this);
  if ( !p.isActive() )
    return;
  p.setRenderHint(QPainter::SmoothPixmapTransform, true);
  // Visual alpha is the upstream PNG's own baked alpha. We paint at full
  // painter opacity; the PNG's per-pixel alpha does the rest.
  p.setOpacity(1.0);

  const QRect bounds = rect();
  const QRect dst = compute_dest_rect(bounds, m_pixmap.size(),
                                      parse_anchor(m_anchor),
                                      /*margin=*/16);

  if ( !dst.isEmpty() )
    p.drawPixmap(dst, m_pixmap);
}

bool DokiStickerOverlayWidget::eventFilter(QObject *watched, QEvent *event)
{
  if ( watched != m_target )
    return false;
  switch ( event->type() )
  {
    case QEvent::Resize:
    case QEvent::Move:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::ParentChange:
    case QEvent::ZOrderChange:
      update_geometry();
      break;
    case QEvent::ChildAdded:
      // IDA swaps inner view children (e.g. when switching between
      // disassembly and pseudocode). Defer the re-raise to the next event
      // loop tick so the new child is fully realized first.
      QTimer::singleShot(0, this, [this] { update_geometry(); });
      break;
    default:
      break;
  }
  return false;
}

void disable_subpixel_antialiasing()
{
  if ( !is_idaq() || QApplication::instance() == nullptr )
    return;

  // IDA sets explicit fonts on many widgets (menu bar, views, dialogs), so
  // the application font alone is not enough: patch the flag everywhere.
  // The strategy is replaced (not OR-ed): PreferDefault keeps the platform
  // default, which on Windows is ClearType.
  auto without_subpixel = [](QFont &font) -> bool
  {
    const QFont::StyleStrategy wanted = static_cast<QFont::StyleStrategy>(
        static_cast<int>(QFont::PreferAntialias)
        | static_cast<int>(QFont::NoSubpixelAntialias));
    if ( font.styleStrategy() == wanted )
      return false;
    font.setStyleStrategy(wanted);
    return true;
  };

  int patched = 0;
  QFont app_font = QApplication::font();
  if ( without_subpixel(app_font) )
  {
    QApplication::setFont(app_font);
    ++patched;
  }
  const QWidgetList widgets = QApplication::allWidgets();
  for ( QWidget *widget : widgets )
  {
    if ( widget == nullptr )
      continue;
    QFont font = widget->font();
    if ( without_subpixel(font) )
    {
      widget->setFont(font);
      ++patched;
    }
  }
  if ( patched )
    msg_log("  font: subpixel antialiasing disabled (%d font(s))\n", patched);

  // Widgets created after this point (dialogs, new views) resolve their font
  // later, so re-run once the UI has settled. The re-run only reschedules
  // while it still finds unpatched fonts, so it converges.
  static bool reapply_pending = false;
  if ( patched > 0 && !reapply_pending )
  {
    reapply_pending = true;
    QTimer::singleShot(2000, []()
    {
      reapply_pending = false;
      disable_subpixel_antialiasing();
    });
  }
}

// ---------------------------------------------------------------------------
// DokiOverlayManager
// ---------------------------------------------------------------------------

DokiOverlayManager::DokiOverlayManager()
{
  if ( !is_idaq() || QApplication::instance() == nullptr )
    return;

  // Hook HT_UI so we can reattach when IDA changes the active viewer/widget.
  // We explicitly unhook in shutdown() before destroying the overlay widget;
  // relying only on event_listener_t::~event_listener_t() is too late during
  // IDA close, because UI teardown notifications can otherwise race our
  // widget destruction.
  //
  // owner=nullptr is intentional: the SDK docs say owner should be plugin_t,
  // processor_t, or loader_t. This manager is none of those. Since this hook
  // is never global and shutdown() always unhooks it, an explicit owner is not
  // needed and passing `this` as the old code did gives IDA an invalid owner.
  m_hooked = hook_event_listener(HT_UI, this, nullptr);
}

DokiOverlayManager::~DokiOverlayManager()
{
  shutdown();
}

void DokiOverlayManager::shutdown()
{
  // Stop reacting to IDA UI events before touching Qt widgets. The base
  // event_listener_t destructor would eventually remove this listener, but
  // doing it explicitly here closes the race where IDA close emits HT_UI
  // notifications while our overlay widget is being detached/destroyed.
  m_enabled = false;
  if ( m_hooked )
  {
    unhook_event_listener(HT_UI, this);
    m_hooked = false;
  }

  // Drop the overlay widget after the HT_UI hook is gone. clear_target()
  // detaches the event filter and reparents to nullptr; then delete destroys
  // the widget. m_overlay is a QPointer, so if Qt already deleted the widget
  // through its parent, this block is skipped.
  if ( m_overlay )
  {
    m_overlay->clear_target();
    delete m_overlay;
    m_overlay = nullptr;
  }
  m_current_pixmap_path.clear();
  m_current_theme_name.clear();
  m_current_sticker_file.clear();
}

void DokiOverlayManager::disable_overlay()
{
  m_enabled = false;
  m_current_pixmap_path.clear();
  m_current_anchor.clear();
  if ( m_overlay )
  {
    m_overlay->clear_sticker();
    m_overlay->clear_target();
  }
}

QString DokiOverlayManager::resolve_sticker_path(
    const std::string &installed_theme_name,
    const std::string &sticker_file) const
{
  if ( !is_safe_leaf_name(sticker_file)
    || !is_safe_leaf_name(installed_theme_name) )
    return QString();
  // Primary: themes/<name>/<sticker>
  const std::string primary = path_join(
      path_join(themes_dir(), installed_theme_name), sticker_file);
  if ( is_decodable_png_file(primary) )
    return QString::fromStdString(primary);
  // Fallback: the on-demand asset cache. This lets the overlay recover when
  // the theme folder copy is missing but the sticker was already downloaded.
  const std::string cached = cache_file_path(AssetKind::Sticker, sticker_file);
  if ( !cached.empty() && is_decodable_png_file(cached) )
    return QString::fromStdString(cached);
  // Fallback: assets/stickers/<sticker> (legacy / bundled use).
  const std::string fallback = path_join(
      path_join(assets_dir(), "stickers"), sticker_file);
  if ( is_decodable_png_file(fallback) )
    return QString::fromStdString(fallback);
  return QString();
}

void DokiOverlayManager::update(const std::string &installed_theme_name,
                                const std::string &sticker_file,
                                const std::string &sticker_anchor,
                                bool with_sticker,
                                bool sticker_installed)
{
  if ( !is_idaq() || QApplication::instance() == nullptr )
    return;

  m_current_theme_name   = installed_theme_name;
  m_current_sticker_file = sticker_file;

  if ( !with_sticker || !sticker_installed || sticker_file.empty() )
  {
    disable_overlay();
    return;
  }

  const QString path = resolve_sticker_path(installed_theme_name, sticker_file);
  if ( path.isEmpty() )
  {
    doki::msg_log("  overlay: sticker '%s' not found in theme or assets\n",
                  sticker_file.c_str());
    disable_overlay();
    return;
  }

  if ( !m_overlay )
    ensure_widget();
  if ( !m_overlay )
    return;

  m_overlay->set_sticker(path, sticker_anchor);
  m_current_pixmap_path = path;
  m_current_anchor      = sticker_anchor;
  m_enabled = true;

  attach_to_current();
}

QWidget *DokiOverlayManager::choose_target_widget()
{
  // Helper: walk the descendants of `root` and return the first widget whose
  // class name or object name matches the IDA paint surface markers
  // ("CustomIDAMemo" for the listing, "text_area_t" for the Hex-Rays
  // pseudocode widget). Depth-first, so the inner-most match wins.
  auto find_paint_surface = [](QWidget *root) -> QWidget * {
    if ( root == nullptr )
      return nullptr;
    QWidget *match = nullptr;
    std::function<void(QWidget *)> walk = [&](QWidget *w) {
      if ( w == nullptr )
        return;
      const QMetaObject *mo = w->metaObject();
      const QString cname = mo ? QString::fromLatin1(mo->className())
                               : QString::fromLatin1(w->metaObject()->className());
      const QString oname = w->objectName();
      const bool is_memo = cname.contains("CustomIDAMemo")
                        || oname.contains("CustomIDAMemo");
      const bool is_text = cname.contains("text_area_t")
                        || oname.contains("text_area_t");
      if ( is_memo || is_text )
      {
        if ( match == nullptr )
          match = w;
        return; // don't descend into the matched surface
      }
      const auto kids = w->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly);
      for ( QWidget *k : kids )
        walk(k);
    };
    walk(root);
    return match;
  };

  // 1) Preferred: the actual paint surface inside the active viewer. The
  //    active viewer is the top-level IDA "view" widget, but the actual
  //    QWidget we want to cover is its CustomIDAMemo / text_area_t child
  //    (the one whose paint is the disassembly / pseudocode).
  TWidget *viewer = get_current_viewer();
  if ( viewer != nullptr )
  {
    if ( QWidget *surface = find_paint_surface((QWidget *)viewer) )
      return surface;
    return (QWidget *) viewer;
  }

  // 2) Active widget (any focus widget) - try the same surface search first.
  TWidget *cur = get_current_widget();
  if ( cur != nullptr )
  {
    if ( QWidget *surface = find_paint_surface((QWidget *)cur) )
      return surface;
    return (QWidget *) cur;
  }

  return nullptr;
}

void DokiOverlayManager::ensure_widget()
{
  if ( !m_overlay )
    m_overlay = new DokiStickerOverlayWidget();
}

void DokiOverlayManager::attach_to_current()
{
  if ( !m_enabled )
  {
    if ( m_overlay )
    {
      m_overlay->clear_sticker();
      m_overlay->clear_target();
    }
    return;
  }

  // Qt deletes the overlay widget together with its parent when IDA tears
  // down the view it was attached to. m_enabled and the cached pixmap path
  // survive that; recreate the widget and restore its content so the next
  // ui_current_widget_changed notification can reattach it.
  const bool recreated = m_overlay.isNull();
  ensure_widget();
  if ( recreated && m_overlay )
  {
    if ( m_current_pixmap_path.isEmpty() )
    {
      m_overlay->hide();
      return;
    }
    m_overlay->set_sticker(m_current_pixmap_path, m_current_anchor);
  }

  QWidget *target = choose_target_widget();
  if ( target == nullptr )
  {
    if ( m_overlay )   m_overlay->hide();
    doki::msg_log("  overlay: no active viewer/widget to attach to\n");
    return;
  }

  if ( m_overlay && m_enabled )
    m_overlay->set_target(target);

  if ( m_overlay && m_enabled )
    m_overlay->raise();
}

ssize_t idaapi DokiOverlayManager::on_event(ssize_t code, va_list va)
{
  // Ignore UI churn while the user has disabled the sticker. This prevents
  // minimize/restore, active-widget changes, and child-widget swaps from
  // reattaching or showing a stale overlay.
  if ( !m_enabled )
    return 0;

  // We only care about a few HT_UI notifications.
  switch ( code )
  {
    case ui_current_widget_changed:
    {
      // The active widget changed; re-evaluate the target.
      attach_to_current();
      break;
    }
    case ui_widget_visible:
    {
      TWidget *w = va_arg(va, TWidget *);
      QWidget *qw = w ? (QWidget *)w : nullptr;
      // If a viewer-like widget just became visible, prefer it.
      if ( qw != nullptr && qw == (QWidget *)get_current_viewer() )
        attach_to_current();
      break;
    }
    case ui_widget_invisible:
    case ui_widget_closing:
    {
      // If our target went away, hide until a new active one shows up.
      if ( m_overlay && m_overlay->parentWidget() == nullptr )
        m_overlay->hide();
      break;
    }
    default:
      break;
  }
  return 0;
}

} // namespace doki
