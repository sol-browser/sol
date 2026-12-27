#include "windows/menu_popup.h"
#include <oleacc.h>
#include <wrl/implements.h>

namespace red {
namespace {
using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;

HRESULT Text(BSTR* result, std::wstring_view value) {
  if (!result) return E_POINTER;
  *result = value.empty() ? nullptr : SysAllocStringLen(value.data(), static_cast<UINT>(value.size()));
  return value.empty() ? S_FALSE : *result ? S_OK : E_OUTOFMEMORY;
}
}  // namespace

class MenuAccessible final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IAccessible, IDispatch>> {
 public:
  MenuAccessible(std::weak_ptr<MenuPopup> menu, int level, unsigned long long opening)
      : menu_(std::move(menu)), level_(level), opening_(opening) {}

  STDMETHODIMP GetTypeInfoCount(UINT* count) override { if (!count) return E_POINTER; *count = 0; return S_OK; }
  STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
  STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
  STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }
  STDMETHODIMP get_accParent(IDispatch** result) override {
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    if (!result) return E_POINTER;
    *result = nullptr;
    return level ? AccessibleObjectFromWindow(level->window, OBJID_WINDOW, IID_IDispatch, reinterpret_cast<void**>(result)) : S_FALSE;
  }
  STDMETHODIMP get_accChildCount(LONG* result) override {
    if (!result) return E_POINTER;
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    *result = level ? static_cast<LONG>(level->rows.size()) : 0;
    return S_OK;
  }
  STDMETHODIMP get_accChild(VARIANT, IDispatch** result) override {
    if (!result) return E_POINTER;
    *result = nullptr;
    return S_FALSE;
  }
  STDMETHODIMP get_accName(VARIANT child, BSTR* result) override {
    const auto menu = menu_.lock();
    const auto* row = Row(Current(menu), child);
    return Text(result, row ? std::wstring_view(row->label) : std::wstring_view());
  }
  STDMETHODIMP get_accValue(VARIANT child, BSTR* result) override {
    const auto menu = menu_.lock();
    const auto* row = Row(Current(menu), child);
    return Text(result, row && row->slider ? std::wstring_view(row->shortcut) : std::wstring_view());
  }
  STDMETHODIMP get_accDescription(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP get_accHelp(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP get_accHelpTopic(BSTR* file, VARIANT, LONG* topic) override {
    if (!file || !topic) return E_POINTER;
    *file = nullptr;
    *topic = 0;
    return S_FALSE;
  }
  STDMETHODIMP get_accKeyboardShortcut(VARIANT child, BSTR* result) override {
    const auto menu = menu_.lock();
    const auto* row = Row(Current(menu), child);
    return Text(result, row && !row->slider ? std::wstring_view(row->shortcut) : std::wstring_view());
  }
  STDMETHODIMP get_accRole(VARIANT child, VARIANT* result) override {
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    const auto* row = Row(level, child);
    if (!result) return E_POINTER;
    VariantInit(result);
    if (!level || (!row && !Self(child))) return E_INVALIDARG;
    SetId(result, row ? row->separator ? ROLE_SYSTEM_SEPARATOR : row->slider ? ROLE_SYSTEM_SLIDER : ROLE_SYSTEM_MENUITEM : ROLE_SYSTEM_MENUPOPUP);
    return S_OK;
  }
  STDMETHODIMP get_accState(VARIANT child, VARIANT* result) override {
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    const auto* row = Row(level, child);
    if (!result) return E_POINTER;
    VariantInit(result);
    if (!level || (!row && !Self(child))) return E_INVALIDARG;
    LONG flags = 0;
    if (row) {
      if (!row->enabled) flags |= STATE_SYSTEM_UNAVAILABLE;
      else if (!row->separator) flags |= STATE_SYSTEM_SELECTABLE | STATE_SYSTEM_FOCUSABLE;
      if (row->checked) flags |= STATE_SYSTEM_CHECKED;
      if (row->submenu) flags |= STATE_SYSTEM_HASPOPUP |
          (level->expanded + 1 == child.lVal ? STATE_SYSTEM_EXPANDED : STATE_SYSTEM_COLLAPSED);
      if (level->selected + 1 == child.lVal) {
        flags |= STATE_SYSTEM_SELECTED;
        if (GetFocus() == level->window) flags |= STATE_SYSTEM_FOCUSED;
      }
      const auto top = level->tops[child.lVal - 1] - level->scroll;
      if (top + MenuRowHeight(*row) <= 5 || top >= level->bounds.height - 5) flags |= STATE_SYSTEM_OFFSCREEN;
    } else if (GetFocus() == level->window) {
      flags = STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_FOCUSED;
    }
    SetId(result, flags);
    return S_OK;
  }
  STDMETHODIMP get_accFocus(VARIANT* result) override {
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    if (!result) return E_POINTER;
    VariantInit(result);
    if (!level || GetFocus() != level->window) return S_FALSE;
    SetId(result, level->selected + 1);
    return S_OK;
  }
  STDMETHODIMP get_accSelection(VARIANT* result) override {
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    if (!result) return E_POINTER;
    VariantInit(result);
    if (!level || level->selected < 0) return S_FALSE;
    SetId(result, level->selected + 1);
    return S_OK;
  }
  STDMETHODIMP get_accDefaultAction(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP accSelect(LONG flags, VARIANT child) override {
    const auto menu = menu_.lock();
    auto* level = Current(menu);
    const auto* row = Row(level, child);
    if (!row || !row->enabled || row->separator || !(flags & (SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION))) return E_INVALIDARG;
    if ((flags & SELFLAG_TAKEFOCUS) && GetForegroundWindow() == level->window) SetFocus(level->window);
    menu->Select(*level, child.lVal - 1, true);
    return S_OK;
  }
  STDMETHODIMP accLocation(LONG* x, LONG* y, LONG* width, LONG* height, VARIANT child) override {
    if (!x || !y || !width || !height) return E_POINTER;
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    RECT rect{};
    if (Row(level, child)) rect = menu->RowScreenBounds(*level, child.lVal - 1);
    else if (!level || !Self(child) || !GetWindowRect(level->window, &rect)) return E_INVALIDARG;
    *x = rect.left; *y = rect.top; *width = rect.right - rect.left; *height = rect.bottom - rect.top;
    return S_OK;
  }
  STDMETHODIMP accNavigate(LONG direction, VARIANT from, VARIANT* result) override {
    if (!result) return E_POINTER;
    VariantInit(result);
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    if (!level || (!Row(level, from) && !Self(from))) return E_INVALIDARG;
    const auto count = static_cast<LONG>(level->rows.size());
    LONG child = 0;
    switch (direction) {
      case NAVDIR_FIRSTCHILD: if (Self(from)) child = 1; break;
      case NAVDIR_LASTCHILD: if (Self(from)) child = count; break;
      case NAVDIR_NEXT: case NAVDIR_DOWN: child = from.lVal + 1; break;
      case NAVDIR_PREVIOUS: case NAVDIR_UP: child = from.lVal - 1; break;
    }
    if (child < 1 || child > count) return S_FALSE;
    SetId(result, child);
    return S_OK;
  }
  STDMETHODIMP accHitTest(LONG x, LONG y, VARIANT* result) override {
    if (!result) return E_POINTER;
    VariantInit(result);
    const auto menu = menu_.lock();
    const auto* level = Current(menu);
    RECT window{};
    const POINT point{x, y};
    if (!level || !GetWindowRect(level->window, &window) || !PtInRect(&window, point)) return S_FALSE;
    for (int i = 0; i < static_cast<int>(level->rows.size()); ++i) {
      const auto rect = menu->RowScreenBounds(*level, i);
      if (PtInRect(&rect, point)) { SetId(result, i + 1); return S_OK; }
    }
    SetId(result, CHILDID_SELF);
    return S_OK;
  }
  STDMETHODIMP accDoDefaultAction(VARIANT child) override {
    const auto menu = menu_.lock();
    auto* level = Current(menu);
    const auto* row = Row(level, child);
    if (!row || !row->enabled || row->separator) return E_INVALIDARG;
    menu->Choose(*level, child.lVal - 1);
    return S_OK;
  }
  STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
  STDMETHODIMP put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

 private:
  MenuPopup::Level* Current(const std::shared_ptr<MenuPopup>& menu) const {
    if (!menu) return nullptr;
    auto& level = menu->levels_[level_];
    return level.open && level.opening == opening_ ? &level : nullptr;
  }
  static bool Self(VARIANT child) { return child.vt == VT_I4 && child.lVal == CHILDID_SELF; }
  static const MenuRow* Row(const MenuPopup::Level* level, VARIANT child) {
    return level && child.vt == VT_I4 && child.lVal > 0 && static_cast<size_t>(child.lVal) <= level->rows.size() ?
        &level->rows[child.lVal - 1] : nullptr;
  }
  static void SetId(VARIANT* result, LONG id) { result->vt = VT_I4; result->lVal = id; }

  std::weak_ptr<MenuPopup> menu_;
  int level_;
  unsigned long long opening_;
};

LRESULT MenuPopup::Accessible(Level& level, WPARAM w) {
  const auto accessible = Make<MenuAccessible>(weak_from_this(), level.index, level.opening);
  return accessible ? LresultFromObject(IID_IAccessible, w, accessible.Get()) : 0;
}
}  // namespace red
