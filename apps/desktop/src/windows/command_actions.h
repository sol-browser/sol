#pragma once
#include "navigation/shortcuts.h"
#include "interface_strings.h"
#include <array>
#include "integrations/providers.h"
namespace red {
inline std::string_view CommandDocumentUrl(std::string_view name, std::string_view notes_provider = "googleDocs") {
  if (name == "newNote") return notes_provider == "word" ? "https://word.new/" : "https://docs.new/";
  if (name == "newGoogleDoc") return "https://docs.new/";
  if (name == "newWordDoc") return "https://word.new/";
  if (name == "newFigmaDesign") return "https://figma.new/";
  return {};
}
inline std::string_view EnabledDocumentUrl(std::string_view name, std::string_view notes_provider, const IntegrationSettings& settings) {
  if (name == "newNote") {
    if (IntegrationEnabled(settings, notes_provider)) return CommandDocumentUrl(name, notes_provider);
    const auto fallback = notes_provider == "word" ? "googleDocs" : "word";
    return IntegrationEnabled(settings, fallback) ? CommandDocumentUrl(name, fallback) : std::string_view{};
  }
  const auto provider = name == "newGoogleDoc" ? "googleDocs" : name == "newWordDoc" ? "word" : "figma";
  return IntegrationEnabled(settings, provider) ? CommandDocumentUrl(name) : std::string_view{};
}
struct CommandActionDefinition {
  std::string_view name, icon;
  Shortcut shortcut;
  InterfaceMessage label;
  std::array<std::string_view, 4> aliases;
};

inline constexpr CommandActionDefinition kCommandActions[] = {
    {"settings", "gear", Shortcut::Settings, InterfaceMessage::CommandActionSettings, {"preferences", "настройки"}},
    {"siteSearchSettings", "listFilter", Shortcut::Settings, InterfaceMessage::CommandActionSiteSearchSettings, {"site search", "search settings", "поиск по сайтам"}},
    {"downloads", "download", Shortcut::Downloads, InterfaceMessage::CommandActionDownloads, {"view downloads", "загрузки"}},
    {"historyPage", "history", Shortcut::HistoryPage, InterfaceMessage::CommandActionHistoryPage, {"history", "история"}},
    {"reopenClosed", "undo", Shortcut::ReopenClosed, InterfaceMessage::CommandActionReopenClosed, {"restore tab", "восстановить вкладку"}},
    {"sidebar", "sidebar", Shortcut::Sidebar, InterfaceMessage::CommandActionSidebar, {"show sidebar", "hide sidebar", "боковая панель"}},
    {"newWindow", "popup", Shortcut::NewWindow, InterfaceMessage::CommandActionNewWindow, {"новое окно"}},
    {"newPrivateWindow", "private", Shortcut::NewPrivateWindow, InterfaceMessage::CommandActionNewPrivateWindow, {"new incognito window", "инкогнито"}},
    {"reload", "reload", Shortcut::Reload, InterfaceMessage::CommandActionReload, {"refresh", "обновить"}},
    {"reloadBypass", "bolt", Shortcut::ReloadBypass, InterfaceMessage::CommandActionReloadBypass, {"hard reload"}},
    {"pin", "pin", Shortcut::Pin, InterfaceMessage::CommandActionPin, {"pin current tab", "закрепить вкладку"}},
    {"back", "back", Shortcut::Back, InterfaceMessage::CommandActionBack, {"back", "назад"}},
    {"forward", "forward", Shortcut::Forward, InterfaceMessage::CommandActionForward, {"forward", "вперёд"}},
    {"devTools", "terminal", Shortcut::DevTools, InterfaceMessage::CommandActionDevTools, {"devtools", "inspect", "инструменты разработчика"}},
    // Developer mode (windows/developer_mode.h): DevTools on a panel, and the switch for this site.
    // They need a page as DevTools does; CommandBar::Execute runs them by name.
    {"devConsole", "terminal", Shortcut::DevTools, InterfaceMessage::CommandActionDevConsole, {"console", "javascript console", "консоль"}},
    {"devNetwork", "globe", Shortcut::DevTools, InterfaceMessage::CommandActionDevNetwork, {"network", "network panel", "сеть"}},
    {"devInspect", "crop", Shortcut::DevTools, InterfaceMessage::CommandActionDevInspect, {"inspect element", "pick element", "выбрать элемент"}},
    {"developerSite", "code", Shortcut::DevTools, InterfaceMessage::CommandActionDeveloperSite, {"developer mode", "dev mode", "режим разработчика"}},
    {"print", "print", Shortcut::Print, InterfaceMessage::CommandActionPrint, {"print", "печать"}},
    {"copyUrl", "clipboard", Shortcut::CopyUrl, InterfaceMessage::CommandActionCopyUrl, {"super copy", "clean link", "copy clean url", "скопировать ссылку"}},
    {"copyMarkdown", "hash", Shortcut::CopyMarkdown, InterfaceMessage::CommandActionCopyMarkdown, {"copy markdown link", "md link", "скопировать как markdown"}},
    {"copyRichLink", "link", Shortcut::CopyRichLink, InterfaceMessage::CommandActionCopyRichLink, {"copy title link", "formatted link", "скопировать ссылку с названием"}},
    {"capture", "crop", Shortcut::Capture, InterfaceMessage::CommandActionCapture, {"screenshot area", "select area", "snip", "выделить область"}},
    {"screenshot", "shot", Shortcut::Screenshot, InterfaceMessage::CommandActionScreenshot, {"capture", "screenshot", "скриншот"}},
    {"fullPageScreenshot", "shotFull", Shortcut::FullPageScreenshot, InterfaceMessage::CommandActionFullPageScreenshot, {"capture full page", "full page screenshot", "скриншот страницы"}},
    {"fullscreen", "maximize", Shortcut::Fullscreen, InterfaceMessage::CommandActionFullscreen, {"fullscreen", "полный экран"}},
    {"newGoogleDoc", "filePlus", Shortcut::NewTab, InterfaceMessage::CommandActionNewGoogleDoc, {"new google document", "новый гугл документ"}},
    {"newWordDoc", "fileText", Shortcut::NewTab, InterfaceMessage::CommandActionNewWordDoc, {"new word doc", "новый документ word"}},
    {"newFigmaDesign", "palette", Shortcut::NewTab, InterfaceMessage::CommandActionNewFigmaDesign, {"new figma file", "new figma document", "новый файл фигмы"}},
    {"newNote", "note", Shortcut::NewTab, InterfaceMessage::CommandActionNewNote, {"new document", "новая заметка"}},
};

inline std::optional<Shortcut> CommandShortcut(std::string_view name) {
  for (const auto& action : kCommandActions) if (action.name == name) return action.shortcut;
  return std::nullopt;
}
inline bool CommandNeedsPage(Shortcut action) {
  return action == Shortcut::Reload || action == Shortcut::ReloadBypass || action == Shortcut::Pin ||
      action == Shortcut::Back || action == Shortcut::Forward || action == Shortcut::DevTools || action == Shortcut::Print ||
      action == Shortcut::CopyUrl || action == Shortcut::CopyMarkdown || action == Shortcut::CopyRichLink || action == Shortcut::Screenshot || action == Shortcut::FullPageScreenshot || action == Shortcut::Capture;
}
inline bool CommandAvailable(Shortcut action, bool page, bool standalone, bool back, bool forward) {
  return (!CommandNeedsPage(action) || page) &&
      ((action != Shortcut::Pin && action != Shortcut::Sidebar) || !standalone) &&
      (action != Shortcut::Back || back) && (action != Shortcut::Forward || forward);
}
}  // namespace red
