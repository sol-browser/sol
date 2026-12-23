#include "experiments/easel_board_probe.h"

#include <chrono>
#include <functional>

#include "easels/easel_commands.h"
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/wrapper/cef_closure_task.h"
#include "trust_policy.h"
#include "windows/capture_window.h"
#include "windows/page_capture.h"
#include "workspace/controller.h"

namespace red {
namespace {
constexpr char kSay[] = R"JS(
  const say = (name, value) => console.info('RED_EASEL_BOARD:' + name + ':' + value);
  const until = async test => { for (let i = 0; i < 160; i++) { if (test()) return true; await new Promise(r => setTimeout(r, 50)); } return false; };
  const drawn = () => ['.easel-text', '.easel-link', 'img.easel-item'].map(s => document.querySelectorAll(s).length).join(',') +
    ',' + [...document.querySelectorAll('img.easel-item')].filter(i => i.complete && i.naturalWidth === 40).length;
)JS";
constexpr char kFirst[] = R"JS(
  const ask = r => new Promise(ok => window.cefQuery({ request: JSON.stringify(r), persistent: false, onSuccess: () => ok('ok'), onFailure: c => ok(String(c)) }));
  say('shell_command', await ask({ method: 'tree.createTab', title: 'x', url: 'https://example.com/', expectedRevision: 0 }));
  say('history_command', await ask({ method: 'history.clear', range: 'all' }));
  say('list_command', await ask({ method: 'easels.list' }));
  say('file_link', await ask({ method: 'easel.openLink', url: 'file:///C:/Windows/win.ini' }));
  say('bad_picture', await ask({ method: 'easel.addPicture', data: btoa('<svg/>') }));
  say('stale_save', await ask({ method: 'easel.save', title: 'x', revision: 99, document: '{"items":[]}' }));
  say('ready', await until(() => document.querySelector('.easel-view')));
  const view = document.querySelector('.easel-view');
  const paste = fill => { const data = new DataTransfer(); fill(data); view.dispatchEvent(new ClipboardEvent('paste', { clipboardData: data, bubbles: true, cancelable: true })); };
  paste(d => d.setData('text/plain', 'A note'));
  await until(() => document.querySelector('.easel-writer'));
  view.focus();
  paste(d => d.setData('text/plain', 'https://example.com/page'));
  const canvas = Object.assign(document.createElement('canvas'), { width: 40, height: 30 });
  canvas.getContext('2d').fillRect(0, 0, 40, 30);
  const blob = await new Promise(r => canvas.toBlob(r));
  paste(d => d.items.add(new File([blob], 'square.png', { type: 'image/png' })));
  await until(() => drawn() === '1,1,1,1');
  say('drawn', drawn());
  const name = document.querySelector('.easel-name');
  Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, 'value').set.call(name, 'Smoke board');
  name.dispatchEvent(new Event('input', { bubbles: true }));
  await new Promise(r => setTimeout(r, 900));
  say('status', document.querySelector('.easel-status').dataset.status);
  location.href = 'https://example.com/';
  setTimeout(() => say('locked', location.href), 700);
)JS";
constexpr char kList[] = R"JS(
  await until(() => document.querySelector('.library-easels [data-easel]'));
  say('listed', [...document.querySelectorAll('.library-easels [data-easel] strong')].map(e => e.textContent).join('|'));
)JS";
constexpr char kAgain[] = R"JS(
  await until(() => drawn() === '1,1,1,1');
  say('restored', drawn() + ',' + document.title);
)JS";

constexpr char kCard[] = R"JS(
  const colours = async () => {
    const image = document.querySelector('.easel-card img');
    if (!image) return '';
    await image.decode().catch(() => {});
    const canvas = Object.assign(document.createElement('canvas'), { width: image.naturalWidth, height: image.naturalHeight });
    const context = canvas.getContext('2d'); context.drawImage(image, 0, 0);
    return [1, 3, 5].map(sixth => '#' + [...context.getImageData(canvas.width / 2, canvas.height * sixth / 6, 1, 1).data.slice(0, 3)]
      .map(v => v.toString(16).padStart(2, '0')).join('')).join(',');
  };
  const state = () => document.querySelector('.easel-card')?.dataset.state;
  const saved = async () => { await new Promise(r => setTimeout(r, 900)); await until(() => document.querySelector('.easel-status').dataset.status === 'saved'); };
  const refresh = async () => {
    document.querySelector('.easel-view').focus();
    window.dispatchEvent(new KeyboardEvent('keydown', { code: 'KeyA', key: 'a', ctrlKey: true }));
    await until(() => document.querySelector('[aria-label="Update now"]'));
    document.querySelector('[aria-label="Update now"]').click();
    await until(() => state() === 'updating'); await until(() => state() !== 'updating');
  };
  await until(() => document.querySelector('.easel-card img')?.naturalWidth);
  say('first', await colours()); await saved();
  await refresh(); say('second', await colours()); say('title', document.querySelector('.easel-card strong').textContent); await saved();
  await refresh(); say('moved', state() + '|' + await colours());
  await refresh(); say('failed', state() + '|' + await colours());
  await new Promise(r => setTimeout(r, 1500));
  say('card_done', '1');
)JS";

// The card's page itself (scripts/easel_live_smoke.py has the fixture and what it reports).
constexpr char kLive[] = R"JS(
  Element.prototype.setPointerCapture = () => {};  // Made-up pointers cannot be captured.
  const ask = r => new Promise(ok => window.cefQuery({ request: JSON.stringify(r), persistent: false, onSuccess: () => ok('ok'), onFailure: c => ok(String(c)) }));
  const wait = ms => new Promise(r => setTimeout(r, ms));
  const button = name => document.querySelector(`.easel-card [aria-label="${name}"]`);
  const canvas = () => document.querySelector('.easel-live canvas');
  const at = (x, y) => { const c = canvas(); return '#' + [...c.getContext('2d').getImageData(c.width * x, c.height * y, 1, 1).data.slice(0, 3)]
    .map(v => v.toString(16).padStart(2, '0')).join(''); };
  const point = (type, x, y, buttons) => { const c = canvas(), b = c.getBoundingClientRect();
    c.dispatchEvent(new PointerEvent(type, { bubbles: true, cancelable: true, pointerId: 1, button: type === 'pointermove' ? -1 : 0, buttons,
      clientX: b.left + b.width * x, clientY: b.top + b.height * y })); };
  const press = (x, y) => { point('pointermove', x, y, 0); point('pointerdown', x, y, 1); point('pointerup', x, y, 0); };
  const wake = async () => { button('Use the page here').click(); return until(() => canvas()?.dataset.painted !== undefined); };
  await until(() => document.querySelector('.easel-card img')?.naturalWidth);
  await wait(900);
  say('woken', await wake()); say('place', at(.5, .16) + ',' + at(.02, .5));
  const live = Number(document.querySelector('.easel-card').dataset.live);
  say('foreign', await ask({ method: 'easel.liveInput', live: live + 7, events: [] }) + ',' +
    await ask({ method: 'easel.liveMedia', live, action: 'stop' }) + ',' + await fetch(`sol://ui/easel-frame/${live + 7}/0`).then(r => r.ok, () => false));
  const pressed = performance.now(); press(.5, .16);
  say('clicked', await until(() => at(.5, .16) === '#00ff00')); say('delay', Math.round(performance.now() - pressed));
  press(.5, .5);
  const keys = document.querySelector('.easel-live textarea');
  keys.dispatchEvent(new FocusEvent('focusin', { bubbles: true }));
  await wait(200);
  for (const [key, keyCode] of [['h', 72], ['i', 73], ['ї', 221]]) for (const type of ['keydown', 'keyup'])
    keys.dispatchEvent(new KeyboardEvent(type, { key, keyCode, bubbles: true, cancelable: true }));
  keys.value = '☀'; keys.dispatchEvent(new InputEvent('input', { bubbles: true, data: '☀' }));
  await wait(500);
  press(.5, .5); press(.5, .5);
  canvas().dispatchEvent(new WheelEvent('wheel', { bubbles: true, cancelable: true, deltaY: 120,
    clientX: canvas().getBoundingClientRect().left + 100, clientY: canvas().getBoundingClientRect().top + 280 }));
  await wait(700);
  const before = Number(canvas().dataset.frames); await wait(3000);
  say('frames', Number(canvas().dataset.frames) - before);
  say('session', await until(() => button('Pause')) + ',' + document.querySelector('.easel-card strong').textContent);
  button('Pause')?.click(); say('paused', await until(() => button('Play')));
  button('Play')?.click(); say('resumed', await until(() => button('Pause'))); await wait(500);  // For the page's own report.
  button('Back to a picture').click(); await until(() => !canvas() && document.querySelector('.easel-card img').naturalWidth);
  const image = document.querySelector('.easel-card img'); await image.decode().catch(() => {});
  const still = Object.assign(document.createElement('canvas'), { width: image.naturalWidth, height: image.naturalHeight });
  still.getContext('2d').drawImage(image, 0, 0);
  say('asleep', '#' + [...still.getContext('2d').getImageData(still.width / 2, still.height * .16, 1, 1).data.slice(0, 3)].map(v => v.toString(16).padStart(2, '0')).join(''));
  await wait(1500); say('count', 'after sleep');
  say('again', await wake()); await wait(700); press(.5, .16); await wait(1500);
  press(.98, .02);  // The link: its page opens as a tab, and the board is out of sight.
  await until(() => document.visibilityState === 'hidden'); say('away', document.visibilityState);
  await wait(6000); say('count', 'out of sight'); say('card_done', '1');
)JS";

// A real website with a player (scripts/easel_site_check.py): it is played, paused, resumed and put to sleep.
constexpr char kSite[] = R"JS(
  Element.prototype.setPointerCapture = () => {};
  const wait = ms => new Promise(r => setTimeout(r, ms));
  const button = name => document.querySelector(`.easel-card [aria-label="${name}"]`);
  const canvas = () => document.querySelector('.easel-live canvas');
  const strip = () => [...document.querySelectorAll('.easel-card-strip strong, .easel-card-strip small')].map(e => e.textContent).join(' | ');
  const point = (type, buttons) => { const c = canvas(), b = c.getBoundingClientRect();
    c.dispatchEvent(new PointerEvent(type, { bubbles: true, cancelable: true, pointerId: 1, button: type === 'pointermove' ? -1 : 0, buttons,
      clientX: b.left + b.width / 2, clientY: b.top + b.height / 2 })); };
  const frames = async name => { const before = Number(canvas()?.dataset.frames); say(name + '_from', before); await wait(4000);
    say(name, ((Number(canvas()?.dataset.frames) - before) / 4).toFixed(1)); };
  await until(() => document.querySelector('.easel-card img')?.naturalWidth);
  await wait(5000); say('sleeping', strip()); await frames('fps_card_asleep');
  button('Use the page here').click();
  say('woken', await until(() => canvas()?.dataset.painted !== undefined));
  await wait(5000);
  say('by_itself', !!button('Pause'));
  if (!button('Pause')) { point('pointermove', 0); point('pointerdown', 1); point('pointerup', 0); }
  say('playing', await until(() => button('Pause'))); await wait(3000);
  await frames('fps_playing'); say('strip', strip());
  button('Pause')?.click(); say('paused', await until(() => button('Play'))); await wait(2000); await frames('fps_paused');
  button('Play')?.click(); say('resumed', await until(() => button('Pause'))); await wait(3000); say('still', !!button('Pause'));
  button('Back to a picture').click();
  say('asleep', await until(() => !canvas()) + ' ' + strip());
  await wait(2000); button('Use the page here').click(); await until(() => canvas()?.dataset.painted !== undefined); await wait(5000);
  if (!button('Pause')) { point('pointermove', 0); point('pointerdown', 1); point('pointerup', 0); }
  say('playing_again', await until(() => button('Pause'))); await wait(4000);
  button('Back to a picture').click(); await until(() => !canvas());
  await wait(2000); say('card_done', '1');
)JS";

// The capture window over the fixture, then its answer for the three bands (400 x 300 CSS pixels).
void CaptureCard(std::weak_ptr<State> weak, std::string area, int tries) {
  const auto state = weak.lock();
  if (!state || !tries) return;
  const auto store = EaselStoreOf(*state);
  const auto boards = store.List(0);
  const auto cards = boards.empty() ? std::vector<std::string>{} : store.Cards(boards[0].id);
  if (!cards.empty()) {
    auto data = CefDictionaryValue::Create(); data->SetString("card", cards[0]);
    state->Record("easel_card_waiting", data);
    state->workspace->OpenInternalAddress(EaselUrl(boards[0].id));
    return;
  }
  const auto capture = state->capture_window ? state->capture_window->browser() : nullptr;
  if (capture && tries % 8 == 0)
    capture->GetMainFrame()->ExecuteJavaScript(std::string("window.cefQuery({request:JSON.stringify({method:'capture.finish',kind:'rect',action:'easel',board:'',")
        +
        "source:'view'," + area + "}),persistent:false,onSuccess(){},onFailure(){}})", capture->GetMainFrame()->GetURL(), 0);
  CefPostDelayedTask(TID_UI, base::BindOnce(CaptureCard, weak, area, tries - 1), 250);
}

int WindowlessPages(const std::shared_ptr<State>& state) {
  int pages = 0;
  for (const auto& [id, browser] : state->browsers) pages += browser->GetHost()->IsWindowRenderingDisabled();
  return pages;
}

void Run(CefRefPtr<CefBrowser> page, const std::string& body) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page, std::string source) {
    page->GetMainFrame()->ExecuteJavaScript(source, page->GetMainFrame()->GetURL(), 0);
  }, page, "(async () => {" + std::string(kSay) + body + "})()"), 300);
}
}  // namespace

// A pinned board leaves memory while another tab is in front, then is opened again.
void UnloadBoard(std::weak_ptr<State> weak, std::string url, int step) {
  const auto s = weak.lock();
  if (!s || !s->workspace) return;
  const auto next = [&](int ms) { CefPostDelayedTask(TID_UI, base::BindOnce(UnloadBoard, weak, url, step + 1), ms); };
  std::string id;
  const auto snapshot = s->workspace->Snapshot();
  const auto nodes = snapshot->GetList("nodes");
  for (size_t i = 0; nodes && i < nodes->GetSize(); ++i)
    if (const auto node = nodes->GetDictionary(i); node->GetString("url").ToString() == url) id = node->GetString("id").ToString();
  if (step == 0) {
    auto pin = CefDictionaryValue::Create();
    pin->SetString("method", "tree.pin"); pin->SetString("id", id); pin->SetBool("value", true);
    pin->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
    s->workspace->Handle(pin, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
    next(1000);
  } else if (step == 1) {
    s->workspace->OpenLink(CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-url").ToString(), true);
    next(2500);
  } else if (step == 2) {
    s->workspace->AutoArchiveUnload(id, [weak](bool closed) {
      const auto state = weak.lock(); if (!state) return;
      auto data = CefDictionaryValue::Create(); data->SetBool("closed", closed); state->Record("easel_board_unloaded", data);
    });
    next(1500);
  } else {
    auto data = CefDictionaryValue::Create(); data->SetBool("live", s->workspace->LiveBrowser(id) != nullptr);
    s->Record("easel_board_gone", data);
    s->easel_board_phase = 0;
    s->workspace->OpenInternalAddress(url);
  }
}

void OnEaselBoardProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (state->easel_board_probe.empty()) return;
  if (state->easel_board_probe == "unload") {
    if (state->easel_board_phase == 0 && HasWebScheme(url)) {  // The run before left a website in front.
      const auto boards = EaselStoreOf(*state).List(0);
      if (!boards.empty()) state->workspace->OpenInternalAddress(EaselUrl(boards[0].id));
      return;
    }
    if (state->easel_board_phase != 0 || EaselIdFromUrl(url).empty()) return;
    state->easel_board_phase = 1; state->easel_board_probe = "again";  // Its second load is checked like after a restart.
    CefPostDelayedTask(TID_UI, base::BindOnce(UnloadBoard, std::weak_ptr<State>(state), url, 0), 1000);
    return;
  }
  const bool again = state->easel_board_probe == "again";
  const bool live = state->easel_board_probe == "live";
  const bool site = state->easel_board_probe == "site";
  if (live || site || state->easel_board_probe == "card") {
    if (state->easel_board_phase == 0 && HasWebScheme(url)) {
      state->easel_board_phase = 1;
      if (!site) CefPostDelayedTask(TID_UI, base::BindOnce([](CefRefPtr<CefBrowser> page) {
        page->GetMainFrame()->ExecuteJavaScript("scrollTo(0,1400)", "", 0);
      }, page), 1000);
      CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, std::string area) {
        if (const auto s = weak.lock()) { StartCapturePicker(s); CaptureCard(s, area, 60); }
      }, std::weak_ptr<State>(state), std::string(site ? "x:0,y:56,width:800,height:500" : "x:100,y:1400,width:400,height:300")), site ? 7000 : 2000);
    } else if (state->easel_board_phase == 1 && !EaselIdFromUrl(url).empty()) {
      state->easel_board_phase = 2; Run(page, live ? kLive : site ? kSite : kCard);
    }
    return;
  }
  if (!again && state->easel_board_phase == 0 && HasWebScheme(url)) {
    state->easel_board_phase = 1;
    CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak) {
      if (const auto s = weak.lock()) OpenNewEasel(s);
    }, std::weak_ptr<State>(state)), 1000);
  } else if (state->easel_board_phase == (again ? 0 : 1) && !EaselIdFromUrl(url).empty()) {
    // After the restart the workspace brings the board's tab back by itself.
    state->easel_board_phase = 2;
    auto data = CefDictionaryValue::Create();
    data->SetBool("ui_profile", state->ui_context && page->GetHost()->GetRequestContext()->IsSharingWith(state->ui_context));
    data->SetBool("registered", state->internal_pages.contains(page->GetIdentifier()));
    state->Record("easel_board_opened", data);
    Run(page, again ? kAgain : kFirst);
  }
}

void ObserveEaselBoardProbe(const std::shared_ptr<State>& state, const std::string& message) {
  constexpr std::string_view prefix = "RED_EASEL_BOARD:";
  if (state->easel_board_probe.empty() || !message.starts_with(prefix)) return;
  auto data = CefDictionaryValue::Create();
  data->SetString("message", message.substr(prefix.size(), 200));
  if (message.starts_with("RED_EASEL_BOARD:count:")) data->SetInt("windowless", WindowlessPages(state));
  state->Record("easel_board_probe", data);
  if (message.starts_with("RED_EASEL_BOARD:restored:")) {  // The list is a section of the Library, in the shell.
    state->workspace->OpenEasels();
    if (const auto shell = state->browsers.find(state->shell_id); shell != state->browsers.end()) Run(shell->second, kList);
    return;
  }
  if (message.starts_with("RED_EASEL_BOARD:listed:"))  // A website as well: the run's common checks need one.
    state->workspace->OpenLink(CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-url").ToString(), true);
  else if (!message.starts_with("RED_EASEL_BOARD:locked:") && !message.starts_with("RED_EASEL_BOARD:card_done:")) return;
  auto saved = CefDictionaryValue::Create();
  const auto store = EaselStoreOf(*state);
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  const auto boards = store.List(now);
  saved->SetInt("boards", static_cast<int>(boards.size()));
  if (boards.size() == 1) {
    const auto board = store.Load(boards[0].id);
    saved->SetString("title", boards[0].title); saved->SetString("document", board ? board->json : "");
    saved->SetInt("waiting", static_cast<int>(store.Cards(boards[0].id).size()));
    int pictures = 0;
    std::error_code error;
    for (const auto& file : std::filesystem::directory_iterator(state->profile / "BrowserData" / "Easels" / boards[0].id, error)) pictures += file.path().extension() == L".png";
    saved->SetInt("pictures", pictures);
  }
  saved->SetInt("windowless", WindowlessPages(state));
  state->Record("easel_board_saved", saved);
  state->easel_board_done = true;
}
}  // namespace red
