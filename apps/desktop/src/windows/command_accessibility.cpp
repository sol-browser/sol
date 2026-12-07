#include "windows/command_bar.h"
#include <oleacc.h>
#include <wrl/implements.h>

namespace red {
namespace {
using Microsoft::WRL::ChainInterfaces;
using Microsoft::WRL::ClassicCom;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
constexpr long kEdit = 1, kFirstRow = 2;

HRESULT Text(BSTR* result, std::string_view value) {
  if (!result) return E_POINTER;
  const auto wide = CefString(std::string(value)).ToWString();
  *result = wide.empty() ? nullptr : SysAllocStringLen(wide.data(), static_cast<UINT>(wide.size()));
  return wide.empty() ? S_FALSE : *result ? S_OK : E_OUTOFMEMORY;
}
HRESULT Number(VARIANT* result, long value) {
  if (!result) return E_POINTER;
  VariantInit(result);
  result->vt = VT_I4;
  result->lVal = value;
  return S_OK;
}
}

class CommandAccessible final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, ChainInterfaces<IAccessible, IDispatch>> {
 public:
  CommandAccessible(std::weak_ptr<CommandBar> bar, int request) : bar_(std::move(bar)), request_(request) {}
  STDMETHODIMP GetTypeInfoCount(UINT* count) override { if (!count) return E_POINTER; *count = 0; return S_OK; }
  STDMETHODIMP GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
  STDMETHODIMP GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
  STDMETHODIMP Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

  STDMETHODIMP get_accParent(IDispatch** result) override {
    if (!result) return E_POINTER;
    *result = nullptr;
    const auto bar = Current();
    return bar ? AccessibleObjectFromWindow(bar->window_, OBJID_WINDOW, IID_IDispatch, reinterpret_cast<void**>(result)) : S_FALSE;
  }
  STDMETHODIMP get_accChildCount(long* result) override {
    if (!result) return E_POINTER;
    const auto bar = Current();
    *result = bar ? static_cast<long>(bar->rows_.size()) + 1 : 0;
    return S_OK;
  }
  STDMETHODIMP get_accChild(VARIANT, IDispatch** result) override {
    if (!result) return E_POINTER;
    *result = nullptr;
    return S_FALSE;
  }
  STDMETHODIMP get_accName(VARIANT child, BSTR* result) override {
    const auto bar = Current();
    const auto id = Id(bar, child);
    if (id == CHILDID_SELF || id == kEdit)
      return Text(result, bar->Message(id == kEdit ? InterfaceMessage::CommandAddress : InterfaceMessage::CommandSuggestions));
    if (id < kFirstRow) return E_INVALIDARG;
    const auto& row = bar->rows_[id - kFirstRow];
    const auto position = bar->Message(InterfaceMessage::CommandRowPosition);
    const auto index = std::to_string(id - kFirstRow + 1);
    const auto count = std::to_string(bar->rows_.size());
    return Text(result, row.title + (row.detail.empty() ? "" : ", " + row.detail) + ", " +
        FormatInterfaceText(position, {{"index", index}, {"count", count}}));
  }
  STDMETHODIMP get_accValue(VARIANT child, BSTR* result) override {
    const auto bar = Current();
    return Text(result, Id(bar, child) == kEdit ? bar->EditText() : std::string());
  }
  STDMETHODIMP get_accDescription(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP get_accHelp(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP get_accHelpTopic(BSTR* file, VARIANT, long* topic) override {
    if (!file || !topic) return E_POINTER;
    *file = nullptr;
    *topic = 0;
    return S_FALSE;
  }
  STDMETHODIMP get_accKeyboardShortcut(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP get_accRole(VARIANT child, VARIANT* result) override {
    const auto id = Id(Current(), child);
    if (id < 0) return E_INVALIDARG;
    return Number(result, id == CHILDID_SELF ? ROLE_SYSTEM_LIST : id == kEdit ? ROLE_SYSTEM_COMBOBOX : ROLE_SYSTEM_LISTITEM);
  }
  STDMETHODIMP get_accState(VARIANT child, VARIANT* result) override {
    const auto bar = Current();
    const auto id = Id(bar, child);
    if (id < 0) return E_INVALIDARG;
    long flags = 0;
    if (id == kEdit) {
      flags = STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_EXPANDED;
      if (GetFocus() == bar->edit_) flags |= STATE_SYSTEM_FOCUSED;
    } else if (id >= kFirstRow) {
      flags = STATE_SYSTEM_SELECTABLE;
      if (id == Selection(*bar)) flags |= STATE_SYSTEM_SELECTED;
    }
    return Number(result, flags);
  }
  STDMETHODIMP get_accFocus(VARIANT* result) override {
    const auto bar = Current();
    return bar && GetFocus() == bar->edit_ ? Number(result, kEdit) : Empty(result);
  }
  STDMETHODIMP get_accSelection(VARIANT* result) override {
    const auto bar = Current();
    const auto selection = bar ? Selection(*bar) : 0;
    return selection >= kFirstRow ? Number(result, selection) : Empty(result);
  }
  STDMETHODIMP get_accDefaultAction(VARIANT, BSTR* result) override { return Text(result, {}); }
  STDMETHODIMP accSelect(long flags, VARIANT child) override {
    const auto bar = Current();
    const auto id = Id(bar, child);
    if (id == kEdit && (flags & SELFLAG_TAKEFOCUS) && GetForegroundWindow() == bar->window_) {
      SetFocus(bar->edit_);
      return S_OK;
    }
    if (id < kFirstRow || !(flags & (SELFLAG_TAKESELECTION | SELFLAG_TAKEFOCUS))) return E_INVALIDARG;
    bar->Select(id - kFirstRow, true);
    return S_OK;
  }
  STDMETHODIMP accLocation(long* x, long* y, long* width, long* height, VARIANT child) override {
    if (!x || !y || !width || !height) return E_POINTER;
    const auto bar = Current();
    const auto id = Id(bar, child);
    if (id < 0) return E_INVALIDARG;
    RECT rect{};
    if (id == CHILDID_SELF) GetWindowRect(bar->window_, &rect);
    else if (id == kEdit) GetWindowRect(bar->edit_, &rect);
    else {
      rect = bar->RowBounds(id - kFirstRow);
      MapWindowPoints(bar->window_, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    }
    *x = rect.left; *y = rect.top; *width = rect.right - rect.left; *height = rect.bottom - rect.top;
    return S_OK;
  }
  STDMETHODIMP accNavigate(long direction, VARIANT from, VARIANT* result) override {
    const auto bar = Current();
    const auto id = Id(bar, from);
    if (id < 0) return E_INVALIDARG;
    const long count = static_cast<long>(bar->rows_.size()) + 1;
    long next = 0;
    if (id == CHILDID_SELF && direction == NAVDIR_FIRSTCHILD) next = 1;
    if (id == CHILDID_SELF && direction == NAVDIR_LASTCHILD) next = count;
    if (id > 1 && (direction == NAVDIR_PREVIOUS || direction == NAVDIR_UP)) next = id - 1;
    if (id > 0 && id < count && (direction == NAVDIR_NEXT || direction == NAVDIR_DOWN)) next = id + 1;
    return next ? Number(result, next) : Empty(result);
  }
  STDMETHODIMP accHitTest(long x, long y, VARIANT* result) override {
    const auto bar = Current();
    if (!bar) return Empty(result);
    const POINT point{x, y};
    RECT rect{};
    GetWindowRect(bar->window_, &rect);
    if (!PtInRect(&rect, point)) return Empty(result);
    for (long id = 1; id < kFirstRow + static_cast<long>(bar->rows_.size()); ++id) {
      long left = 0, top = 0, width = 0, height = 0;
      VARIANT child{};
      Number(&child, id);
      accLocation(&left, &top, &width, &height, child);
      rect = {left, top, left + width, top + height};
      if (PtInRect(&rect, point)) return Number(result, id);
    }
    return Number(result, CHILDID_SELF);
  }
  STDMETHODIMP accDoDefaultAction(VARIANT child) override {
    const auto bar = Current();
    const auto id = Id(bar, child);
    if (id < kFirstRow || GetForegroundWindow() != bar->window_) return E_INVALIDARG;
    const auto row = bar->rows_[id - kFirstRow];
    bar->Execute(row);
    return S_OK;
  }
  STDMETHODIMP put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
  STDMETHODIMP put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }

 private:
  std::shared_ptr<CommandBar> Current() const {
    auto bar = bar_.lock();
    return bar && bar->open_ && bar->request_ == request_ ? bar : nullptr;
  }
  static long Id(const std::shared_ptr<CommandBar>& bar, VARIANT child) {
    return bar && child.vt == VT_I4 && child.lVal >= 0 && child.lVal < kFirstRow + static_cast<long>(bar->rows_.size()) ? child.lVal : -1;
  }
  static long Selection(const CommandBar& bar) { return CommandSelectionIndex(bar.rows_, bar.selected_) + kFirstRow; }
  static HRESULT Empty(VARIANT* result) {
    if (!result) return E_POINTER;
    VariantInit(result);
    return S_FALSE;
  }
  std::weak_ptr<CommandBar> bar_;
  int request_;
};

LRESULT CommandBar::Accessible(WPARAM w, LPARAM l) {
  if (static_cast<LONG>(l) != OBJID_CLIENT || !open_) return DefWindowProcW(window_, WM_GETOBJECT, w, l);
  const auto object = Make<CommandAccessible>(weak_from_this(), request_);
  return object ? LresultFromObject(IID_IAccessible, w, object.Get()) : 0;
}
}  // namespace red
