//----------------------------------------------------------------------------
// Doki Theme - pseudocode punctuation/operator split implementation.
//----------------------------------------------------------------------------
#include "doki/ctext.h"

#include "doki/log.h"

#include <ida.hpp>
#include <idp.hpp>
#include <kernwin.hpp>
#include <lines.hpp>      // COLOR_ON / COLOR_OFF / COLOR_ESC / COLOR_INV, COLOR_*
#include <hexrays.hpp>    // hxe_func_printed, cfunc_t, vdui_t, get_hexdsp

#include <cstring>
#include <string>
#include <vector>

namespace doki
{

namespace
{

// Characters Hex-Rays emits with COLOR_SYMBOL that read as operators rather
// than as bracket punctuation. Brackets, braces, semicolons and commas stay
// on COLOR_SYMBOL (qproperty-line-fg-punctuation).
constexpr const char *kOperatorChars = "=+-*/%&|^!~<>";

// Second class for the operators. The pseudocode widget renders COLOR_ALTOP
// through qproperty-line-fg-alt-opnd, which no bracket property shares.
constexpr char kOperatorColor = (char)COLOR_ALTOP;

inline bool is_operator_char(char c)
{
  return c != '\0' && std::strchr(kOperatorChars, c) != nullptr;
}

// Re-tag one cfunc's text in place. Returns the number of lines changed.
size_t split_cfunc(cfunc_t *cfunc)
{
  if ( cfunc == nullptr )
    return 0;

  size_t changed = 0;
  for ( size_t i = 0, n = cfunc->sv.size(); i < n; ++i )
  {
    simpleline_t &sl = cfunc->sv[i];
    const std::string rewritten = split_operators_in_line(sl.line.c_str());
    if ( rewritten != sl.line.c_str() )
    {
      sl.line = rewritten.c_str();
      ++changed;
    }
  }
  return changed;
}

// hxe_func_printed is the documented place to edit cfunc_t::sv: the text is
// final, the ctree and microcode are not ours to touch.
ssize_t idaapi hexrays_cb(void * /*ud*/, hexrays_event_t event, va_list va)
{
  if ( event != hxe_func_printed )
    return 0;

  cfunc_t *cfunc = va_arg(va, cfunc_t *);
  const size_t changed = split_cfunc(cfunc);
  if ( changed != 0 )
    doki::msg_log("  pseudocode: split operators on %zu line(s)\n", changed);
  return 0;
}

} // namespace

std::string split_operators_in_line(const std::string &line)
{
  std::string out;
  out.reserve(line.size() + 16);

  std::vector<int> open_codes;   // COLOR_ON codes that are still open
  for ( size_t i = 0; i < line.size(); )
  {
    const char c = line[i];
    const bool has_pair = i + 1 < line.size();

    if ( (c == COLOR_ON || c == COLOR_OFF) && has_pair )
    {
      const int code = (unsigned char)line[i + 1];
      if ( c == COLOR_ON )
        open_codes.push_back(code);
      else
        for ( size_t k = open_codes.size(); k > 0; --k )
          if ( open_codes[k - 1] == code )
          {
            open_codes.resize(k - 1);
            break;
          }
      out.append(line, i, 2);
      i += 2;
      continue;
    }

    if ( c == COLOR_ESC && has_pair )
    {
      out.append(line, i, 2);   // the escaped character is literal text
      i += 2;
      continue;
    }

    if ( c == COLOR_INV )
    {
      out.push_back(c);         // no matching COLOR_OFF
      ++i;
      continue;
    }

    // Only the topmost open code decides. COLOR_ADDR has no closing tag and
    // is followed by a raw address payload, so it never reaches the rewrite.
    const int current = open_codes.empty() ? -1 : open_codes.back();
    if ( current == COLOR_SYMBOL && is_operator_char(c) )
    {
      out += COLOR_ON;
      out += kOperatorColor;
      out += c;
      out += COLOR_OFF;
      out += kOperatorColor;
    }
    else
      out += c;
    ++i;
  }
  return out;
}

PseudocodeOperatorSplit::PseudocodeOperatorSplit()
{
  m_ui_hooked = hook_event_listener(HT_UI, this, nullptr);
  try_install_hexrays();
  // Text generated before the decompiler hook was installed still needs the
  // split, so re-tag whatever pseudocode view is current right now.
  apply_to_widget(get_current_widget());
}

PseudocodeOperatorSplit::~PseudocodeOperatorSplit()
{
  shutdown();
}

bool PseudocodeOperatorSplit::try_install_hexrays()
{
  if ( m_hexrays_installed )
    return true;
  // get_hexdsp() is null until the decompiler plugin is loaded, and the
  // hexapi wrappers dispatch through it without a null check.
  if ( get_hexdsp() == nullptr )
    return false;

  m_hexrays_installed = install_hexrays_callback(hexrays_cb, nullptr);
  if ( !m_hexrays_installed )
    doki::msg_log("pseudocode operator split: decompiler hook unavailable\n");
  return m_hexrays_installed;
}

void PseudocodeOperatorSplit::apply_to_widget(TWidget *widget)
{
  if ( widget == nullptr || get_hexdsp() == nullptr )
    return;

  vdui_t *vu = get_widget_vdui(widget);
  if ( vu == nullptr )
    return;
  cfunc_t *cfunc = vu->cfunc;
  if ( cfunc == nullptr )
    return;

  // The view already painted the old tags, so a changed text needs a repaint.
  if ( split_cfunc(cfunc) != 0 )
    refresh_idaview_anyway();
}

ssize_t idaapi PseudocodeOperatorSplit::on_event(ssize_t code, va_list va)
{
  switch ( code )
  {
    case ui_widget_visible:
    case ui_current_widget_changed:
    {
      TWidget *widget = va_arg(va, TWidget *);
      try_install_hexrays();
      apply_to_widget(widget);
      break;
    }
    default:
      break;
  }
  return 0;
}

void PseudocodeOperatorSplit::shutdown()
{
  if ( m_hexrays_installed )
  {
    remove_hexrays_callback(hexrays_cb, nullptr);
    m_hexrays_installed = false;
  }
  if ( m_ui_hooked )
  {
    unhook_event_listener(HT_UI, this);
    m_ui_hooked = false;
  }
}

} // namespace doki
