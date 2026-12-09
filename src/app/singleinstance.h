#pragma once

#include <optional>
#include <string>
#include <vector>

// Explorer starts one process per selected file for a static context-menu
// verb. collectInvocations() gathers those into a single job: the first
// process becomes the collector and receives the paths of the others for a
// short quiet period. Returns all paths in the collector, or std::nullopt in
// a process that handed its paths over (and should exit).
std::optional<std::vector<std::wstring>> collectInvocations(const std::wstring &verb, const std::vector<std::wstring> &paths);
