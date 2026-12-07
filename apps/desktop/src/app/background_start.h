#pragma once

#include <memory>
#include <string>
#include <vector>

namespace red {
class AppSession;
struct State;

namespace main_detail {
bool CanSourceWindows(const std::shared_ptr<State>& window);
bool TakesTabs(const std::shared_ptr<State>& window);
std::shared_ptr<State> FindWindow(const std::shared_ptr<State>& root, bool (*accepts)(const std::shared_ptr<State>&));
std::shared_ptr<State> WindowSource(const std::shared_ptr<State>& root);
std::vector<std::string> TakeLittleSolLaunchUrls(const AppSession& session, std::vector<std::string>& urls);
void BringForward(const std::shared_ptr<State>& state);
void OpenSol(const std::shared_ptr<State>& root);
void FinishBackgroundStart(const std::shared_ptr<State>& root, int attempts);
void StartBackground(const std::shared_ptr<State>& root);
}  // namespace main_detail
}  // namespace red
