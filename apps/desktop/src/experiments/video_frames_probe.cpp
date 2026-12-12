#include "experiments/video_frames_probe.h"
#include <windows.h>
#include <functional>
#include "include/base/cef_callback.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"
#include "windows/command_bar.h"
#include "windows/sidebar_peek.h"
#include "workspace/controller.h"
namespace red {
namespace {
// Main world of the page: picks YouTube's player or the first <video>, starts it with the
// probe's gesture and reports every 250 ms (1 s while the page is hidden: timer throttling).
constexpr char kSampler[] = R"JS((()=>{if(window.__redVideo)return;window.__redVideo=1;window.__redPhase='start';
const pick=()=>document.querySelector('video.html5-main-video')||document.querySelector('video');
let presented=0,waiting=0,stalled=0,bound=null;
const bind=v=>{if(bound===v)return;bound=v;presented=0;v.addEventListener('waiting',()=>waiting++);v.addEventListener('stalled',()=>stalled++);
const cb=(n,m)=>{presented=m.presentedFrames;if(bound===v)v.requestVideoFrameCallback(cb);};v.requestVideoFrameCallback(cb);};
const first=pick();if(first){first.muted=false;first.play().catch(e=>console.info('RED_VIDEO_ERROR:'+e));}
setInterval(()=>{const v=pick();if(!v)return;bind(v);const q=v.getVideoPlaybackQuality();let ahead=0;
for(let i=0;i<v.buffered.length;i++)if(v.buffered.start(i)<=v.currentTime&&v.buffered.end(i)>=v.currentTime)ahead=v.buffered.end(i)-v.currentTime;
console.info('RED_VIDEO:'+JSON.stringify({p:window.__redPhase,t:Math.round(performance.now()),ct:+v.currentTime.toFixed(3),pf:presented,
tf:q.totalVideoFrames,df:q.droppedVideoFrames,vis:document.visibilityState,focus:document.hasFocus(),rs:v.readyState,paused:v.paused,
ahead:+ahead.toFixed(2),waiting,stalled}));},250);})())JS";

void Evaluate(CefRefPtr<CefBrowser> page, const std::string& script, bool gesture) {
  if (!page || !page->IsValid()) return;
  auto evaluate = CefDictionaryValue::Create();
  evaluate->SetString("expression", script); evaluate->SetBool("userGesture", gesture);
  page->GetHost()->ExecuteDevToolsMethod(0, "Runtime.evaluate", evaluate);
}
using Work = std::function<void(const std::shared_ptr<State>&)>;
void Later(const std::shared_ptr<State>& state, int ms, Work work) {
  CefPostDelayedTask(TID_UI, base::BindOnce([](std::weak_ptr<State> weak, Work work) {
    if (auto state = weak.lock()) work(state);
  }, std::weak_ptr<State>(state), std::move(work)), ms);
}
void Phase(const std::shared_ptr<State>& state, const std::string& name) {
  Evaluate(state->video_frames_page, "window.__redPhase='" + name + "'", false);
  auto data = CefDictionaryValue::Create(); data->SetString("phase", name);
  const HWND root = state->window ? state->window->GetWindowHandle() : nullptr;
  data->SetBool("root_foreground", root && GetForegroundWindow() == root);
  data->SetBool("root_minimized", root && IsIconic(root));
  if (state->video_frames_page && state->video_frames_page->IsValid())
    data->SetBool("page_window_visible", IsWindowVisible(state->video_frames_page->GetHost()->GetWindowHandle()) != FALSE);
  state->Record("video_frames_phase", data);
}

// An opaque topmost window of another kind over |fraction| of Sol's window, as another app
// covering it. No activation: only occlusion changes, not focus.
LRESULT CALLBACK CoverProc(HWND window, UINT message, WPARAM w, LPARAM l) { return DefWindowProcW(window, message, w, l); }
void Cover(const std::shared_ptr<State>& state, double fraction) {
  static const ATOM kind = [] {
    WNDCLASSEXW type{sizeof(type)};
    type.lpfnWndProc = CoverProc; type.hInstance = GetModuleHandleW(nullptr);
    type.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)); type.lpszClassName = L"SolVideoFramesCover";
    return RegisterClassExW(&type);
  }();
  RECT box{};
  if (!state->window || !GetWindowRect(state->window->GetWindowHandle(), &box)) return;
  const int width = fraction >= 1 ? box.right - box.left + 40 : int((box.right - box.left) * fraction);
  const int left = fraction >= 1 ? box.left - 20 : box.left;
  const int top = fraction >= 1 ? box.top - 20 : box.top;
  const int height = box.bottom - box.top + (fraction >= 1 ? 40 : 0);
  state->video_frames_cover = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, MAKEINTATOM(kind), L"Video frames cover",
      WS_POPUP, left, top, width, height, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  if (state->video_frames_cover) ShowWindow(state->video_frames_cover, SW_SHOWNOACTIVATE);
  auto data = CefDictionaryValue::Create(); data->SetDouble("fraction", fraction); data->SetBool("created", state->video_frames_cover != nullptr);
  state->Record("video_frames_cover", data);
}
void Uncover(const std::shared_ptr<State>& state) {
  if (state->video_frames_cover) DestroyWindow(state->video_frames_cover);
  state->video_frames_cover = nullptr;
}
void Activate(const std::shared_ptr<State>& state, const std::string& id) {
  const auto snapshot = state->workspace->Snapshot();
  auto command = CefDictionaryValue::Create(); command->SetString("method", "tree.activate");
  command->SetString("id", id); command->SetDouble("expectedRevision", snapshot->GetDouble("treeRevision"));
  state->workspace->Handle(command, [](int, const std::string&, CefRefPtr<CefDictionaryValue>) {});
}

struct Step { int after; Work work; };
void RunSteps(const std::shared_ptr<State>& state, std::shared_ptr<std::vector<Step>> steps, size_t index) {
  if (index == steps->size()) return;
  Later(state, (*steps)[index].after, [steps, index](const std::shared_ptr<State>& s) {
    (*steps)[index].work(s);
    RunSteps(s, steps, index + 1);
  });
}
}  // namespace

void OnVideoFramesProbeLoad(const std::shared_ptr<State>& state, CefRefPtr<CefBrowser> page, const std::string& url) {
  if (!state->video_frames_probe || state->video_frames_started || !state->workspace) return;
  state->video_frames_started = true;
  state->video_frames_page = page;
  // Muted at the tab: the page's own element stays unmuted (audible playback keeps the video
  // track in background tabs, as for a YouTube viewer), nothing reaches the speakers.
#if CEF_API_ADDED(CEF_EXPERIMENTAL)
  page->GetHost()->SetAudioMuted(true);
#endif
  const std::string video_id = state->workspace->ActiveNode();
  std::string other = CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("probe-video-frames").ToString();
  if (other.empty()) other = url.substr(0, url.find('/', url.find("//") + 2)) + "/other";
  auto steps = std::make_shared<std::vector<Step>>(std::vector<Step>{
    {1500, [](auto& s) { Evaluate(s->video_frames_page, kSampler, true); Phase(s, "warmup"); }},
    {2000, [](auto& s) { Phase(s, "baseline"); }},
    {4000, [](auto& s) { if (s->command_bar) s->command_bar->Open(false); Phase(s, "command_bar"); }},
    {3000, [](auto& s) { if (s->command_bar) s->command_bar->Hide(false); Phase(s, "after_command_bar"); }},
    {2500, [](auto& s) { s->workspace->SetSidebarVisible(false); if (s->sidebar_peek) s->sidebar_peek->Show(); Phase(s, "sidebar_peek"); }},
    {3000, [](auto& s) { if (s->sidebar_peek) s->sidebar_peek->Hide(); s->workspace->SetSidebarVisible(true); Phase(s, "after_sidebar_peek"); }},
    {2500, [other](auto& s) { s->workspace->OpenLink(other, true); Phase(s, "other_tab"); }},
    {4000, [video_id](auto& s) { Activate(s, video_id); Phase(s, "back_from_tab"); }},
    {3000, [](auto& s) { Cover(s, 0.6); Phase(s, "partly_covered"); }},
    {3000, [](auto& s) { Uncover(s); Phase(s, "after_partly_covered"); }},
    {2500, [](auto& s) { Cover(s, 1.0); Phase(s, "covered"); }},
    {4000, [](auto& s) { Uncover(s); Phase(s, "after_covered"); }},
    {3000, [](auto& s) { if (s->window) s->window->Minimize(); Phase(s, "minimized"); }},
    {3500, [](auto& s) { if (s->window) { s->window->Restore(); s->window->Activate(); } Phase(s, "after_minimized"); }},
    {3500, [](auto& s) { Phase(s, "end"); }},
    {600, [](auto& s) { s->video_frames_done = true; s->Record("video_frames_done"); }},
  });
  RunSteps(state, steps, 0);
}

void ObserveVideoFramesProbe(const std::shared_ptr<State>& state, const std::string& message) {
  if (!state->video_frames_probe) return;
  if (message.starts_with("RED_VIDEO_ERROR:")) {
    auto data = CefDictionaryValue::Create(); data->SetString("error", message.substr(16, 300));
    state->Record("video_frames_error", data);
    return;
  }
  if (!message.starts_with("RED_VIDEO:")) return;
  const auto value = CefParseJSON(message.substr(10), JSON_PARSER_RFC);
  if (value && value->GetType() == VTYPE_DICTIONARY) state->Record("video_frames_sample", value->GetDictionary());
}
}  // namespace red
