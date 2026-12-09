//----------------------------------------------------------------------------
// Doki Theme - pseudocode punctuation/operator split.
//
// Hex-Rays tags every bracket, separator and operator character of the
// pseudocode with COLOR_SYMBOL, so a theme can only give all of them one
// color. The pseudocode widget maps color codes to CustomIDAMemo
// qproperty-line-fg-* properties, so re-tagging the operator characters with
// a second code turns them into an independent class:
// qproperty-line-fg-punctuation keeps the brackets and separators,
// qproperty-line-fg-alt-opnd takes the operators.
//----------------------------------------------------------------------------
#pragma once

#include <pro.h>
#include <kernwin.hpp>   // TWidget, HT_UI, hook_event_listener
#include <idp.hpp>       // event_listener_t

#include <string>

namespace doki
{

// Re-tag the operator characters of one pseudocode ctext line. Text that is
// not currently tagged with COLOR_SYMBOL (identifiers, comments, string
// literals, hidden address marks) is copied verbatim, and so are the tag
// escapes themselves. Idempotent: a line that already carries the operator
// tags comes back unchanged.
std::string split_operators_in_line(const std::string &line);

// Keeps the split applied while a Doki theme is active:
//   * hxe_func_printed re-tags every text the decompiler generates;
//   * HT_UI re-tags pseudocode views that were already open when the theme
//     was applied, and retries the decompiler hook when the decompiler
//     plugin loads after Doki.
class PseudocodeOperatorSplit : public event_listener_t
{
public:
  PseudocodeOperatorSplit();
  ~PseudocodeOperatorSplit() override;

  PseudocodeOperatorSplit(const PseudocodeOperatorSplit &) = delete;
  PseudocodeOperatorSplit &operator=(const PseudocodeOperatorSplit &) = delete;

  // Unhook everything. Idempotent.
  void shutdown();

  bool active() const { return m_hexrays_installed; }

  // HT_UI dispatch.
  ssize_t idaapi on_event(ssize_t code, va_list va) override;

private:
  bool try_install_hexrays();
  void apply_to_widget(TWidget *widget);

  bool m_hexrays_installed = false;
  bool m_ui_hooked = false;
};

} // namespace doki
